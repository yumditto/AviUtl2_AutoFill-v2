#include "core/pipeline.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <mutex>
#include <thread>

#include "core/arrival.h"
#include "core/distance.h"
#include "core/parallel.h"

namespace af2 {

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

// 半径の中を始点の強さ1にする（確認表示用）
void mark_disk(ImageF& img, double cx, double cy, double r) {
	const int x0 = std::max(0, static_cast<int>(std::floor(cx - r))), x1 = std::min(img.width - 1, static_cast<int>(std::ceil(cx + r)));
	const int y0 = std::max(0, static_cast<int>(std::floor(cy - r))), y1 = std::min(img.height - 1, static_cast<int>(std::ceil(cy + r)));
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++)
			if (std::hypot(x + 0.5 - cx, y + 0.5 - cy) <= r) img.at(x, y) = 1.0f;
}

// 並列に動く段階の時間を、終わった順に足す
struct Timings {
	std::mutex mutex;
	std::vector<std::pair<std::string, double>>& list;
	explicit Timings(std::vector<std::pair<std::string, double>>& l) : list(l) {}
	void add(const char* name, double ms) {
		std::lock_guard<std::mutex> lock(mutex);
		list.emplace_back(name, ms);
	}
};

// threads > 1 なら別のスレッドで動かす。1なら呼んだ所で動かす
template <typename F>
std::future<void> run_task(int threads, F&& f) {
	if (threads > 1) return std::async(std::launch::async, std::forward<F>(f));
	f();
	std::promise<void> p;
	p.set_value();
	return p.get_future();
}

} // namespace

void compute_arrival(const ArrivalInput& in, ArrivalOutput& out, int threads) {
	threads = std::max(threads, 1);
	const int w = in.alpha.width, h = in.alpha.height;
	const size_t n = in.alpha.pixels.size();
	out.timings.clear();
	Timings tm(out.timings);

	// 形の符号つき距離（入力のアルファだけで決まるので、最初に別のスレッドで始める）
	ImageF sd;
	Image<int16_t> gx, gy;
	const bool need_geom = in.need_geom || in.extend_px > 0.0;
	std::shared_future<void> geom_task = run_task(threads, [&] {
		if (!need_geom) return;
		const auto t0 = Clock::now();
		shape_geometry(in.alpha, sd, gx, gy, std::max(threads / 2, 1));
		tm.add("形の距離", ms_since(t0));
	}).share();

	// 境界の拡張
	auto t0 = Clock::now();
	ImageF shape = in.alpha;
	expand_border(shape, in.border_expand, threads);
	tm.add("境界の拡張", ms_since(t0));

	// 速度マップ（形だけで決まる。橋と並べて動かす）
	const int map_threads = std::max(threads / 2, 1);
	ImageF m;
	auto map_task = run_task(threads, [&] {
		const auto t1 = Clock::now();
		ImageF map;
		if (in.map_border) {
			border_slow_map(shape, in.border_slow, map, map_threads);
			multiply_into(m, map);
		}
		if (in.map_flow) {
			flow_map(shape, in.luma, in.flow, map, map_threads);
			multiply_into(m, map);
		}
		if (in.map_turbulence) {
			turbulence_map(w, h, in.turbulence, map);
			multiply_into(m, map);
		}
		if (!in.map_layer.empty()) {
			layer_map(w, h, in.map_layer, map);
			multiply_into(m, map);
		}
		tm.add("速度マップ", ms_since(t1));
	});

	// ノイズ・レイヤーの始点（形に関係ない）
	ImageF initial, strength;
	auto seed_task = run_task(threads, [&] {
		const auto t1 = Clock::now();
		if (in.source == SourceKind::Noise) {
			noise_seeds(w, h, in.noise, in.sec_to_t, initial, strength);
		} else if (in.source == SourceKind::Layer && !in.layer_value.empty()) {
			layer_seeds(w, h, in.layer_value, initial, strength);
		}
		tm.add("始点", ms_since(t1));
	});

	// 橋（自動・線・レイヤー）。橋は A に足すだけで、見た目には出ない
	t0 = Clock::now();
	ImageF bridge(w, h, 0.0f);
	if (in.bridge_auto) {
		std::vector<Segment> segs;
		out.bridges = auto_bridges(shape, in.bridge_max_distance, segs, map_threads);
		draw_segments(segs, in.bridge_thickness, bridge);
	}
	if (!in.bridge_lines.empty()) draw_segments(in.bridge_lines, in.bridge_thickness, bridge);
	if (!in.bridge_layer.empty()) {
		ImageF placed;
		place_centered(w, h, in.bridge_layer, placed);
		add_bridge(bridge, placed);
	}
	ImageF reach = shape;  // 塗りが通れる所
	add_bridge(reach, bridge);
	ImageF speed;
	speed_from_alpha(reach, in.border, speed);
	tm.add("橋", ms_since(t0));

	// 点の始点（通れる所へ動かす）
	std::vector<Source> sources;
	out.moved = 0;
	if (in.source == SourceKind::Points) {
		strength = ImageF(w, h, 0.0f);
		for (Source src : in.points) {
			const double r = src.radius;
			if (snap_to_opaque(reach, src.x, src.y)) out.moved++;
			sources.push_back(src);
			mark_disk(strength, src.x, src.y, std::max(r, 1.0));
		}
	}

	map_task.get();
	seed_task.get();
	apply_speed_map(speed, m, in.map_influence);

	// 確認表示用の half（FMM と並べて作る）
	auto half_task = run_task(threads, [&] {
		const auto t1 = Clock::now();
		out.shape_half.resize(n);
		out.bridge_half.resize(n);
		out.map_half.clear();
		if (!m.empty()) out.map_half.resize(n);
		for (size_t i = 0; i < n; i++) {
			out.shape_half[i] = float_to_half(std::clamp(shape.pixels[i], 0.0f, 1.0f));
			out.bridge_half[i] = float_to_half(std::clamp(bridge.pixels[i], 0.0f, 1.0f));
			if (!m.empty()) out.map_half[i] = float_to_half(std::clamp(m.pixels[i], 0.0f, 1.0f));
		}
		tm.add("確認表示", ms_since(t1));
	});

	t0 = Clock::now();
	ImageF t;
	out.fmm = fast_marching(speed, sources, t, initial.empty() ? nullptr : &initial);
	tm.add("FMM", ms_since(t0));

	// 形の外の T を延ばす（もう1回 FMM。形からの距離が要るので、形の距離を待つ）と、T を詰める作業を並べて動かす
	ImageF ext;
	auto ext_task = run_task(threads, [&, geom_wait = geom_task] {
		if (!(in.extend_px > 0.0)) return;
		geom_wait.wait();
		const auto t1 = Clock::now();
		extend_outside(in.alpha, t, ext, &sd, static_cast<float>(in.extend_px));
		tm.add("外へ延ばす", ms_since(t1));
	});
	t0 = Clock::now();
	pack_arrival(t, speed, out.packed, &strength, threads);
	out.visible_t_max = visible_t_max(in.alpha, t);
	out.visible_t_min = visible_t_min(in.alpha, t);
	tm.add("詰める", ms_since(t0));

	geom_task.get();
	ext_task.get();
	half_task.get();
	t0 = Clock::now();
	out.geom_half.clear();
	if (need_geom) out.geom_half.resize(n * 4);
	parallel_for(need_geom ? h : 0, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = sd.index(x, y);
				uint16_t* g = &out.geom_half[i * 4];
				g[0] = float_to_half(sd.pixels[i]);
				g[1] = float_to_half(gx.pixels[i]);
				g[2] = float_to_half(gy.pixels[i]);
				float delta = 0.0f;
				if (!ext.empty() && sd.pixels[i] > 0.0f && sd.pixels[i] < kNoShape) {
					const size_t j = sd.index(std::clamp(x + gx.pixels[i], 0, w - 1), std::clamp(y + gy.pixels[i], 0, h - 1));
					if (ext.pixels[i] != kNever && t.pixels[j] != kNever) delta = std::max(ext.pixels[i] - t.pixels[j], 0.0f);
				}
				g[3] = float_to_half(delta);
			}
		}
	});
	tm.add("形の距離を詰める", ms_since(t0));
}

size_t arrival_bytes(const ArrivalOutput& out) {
	return (out.packed.data.size() + out.map_half.size() + out.shape_half.size() + out.bridge_half.size() + out.geom_half.size()) *
		   sizeof(uint16_t);
}

} // namespace af2
