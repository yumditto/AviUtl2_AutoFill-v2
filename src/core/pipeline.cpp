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

void compute_field(const ArrivalInput& in, ArrivalField& f, int threads) {
	threads = std::max(threads, 1);
	const int w = in.alpha.width, h = in.alpha.height;
	const size_t n = in.alpha.pixels.size();
	f.width = w;
	f.height = h;
	f.timings.clear();
	Timings tm(f.timings);

	// 形の符号つき距離（入力のアルファだけで決まるので、最初に別のスレッドで始める）
	f.has_geom = in.need_geom || in.extend_px > 0.0;
	f.sd = ImageF();
	f.gx = Image<int16_t>();
	f.gy = Image<int16_t>();
	auto geom_task = run_task(threads, [&] {
		if (!f.has_geom) return;
		const auto t0 = Clock::now();
		shape_geometry(in.alpha, f.sd, f.gx, f.gy, std::max(threads / 2, 1));
		tm.add("形の距離", ms_since(t0));
	});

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

	// 橋（自動・線・レイヤー）。橋は A に足すだけで、見た目には出ない
	t0 = Clock::now();
	ImageF bridge(w, h, 0.0f);
	f.bridges = AutoBridgeStats{};
	if (in.bridge_auto) {
		std::vector<Segment> segs;
		f.bridges = auto_bridges(shape, in.bridge_max_distance, segs, map_threads);
		draw_segments(segs, in.bridge_thickness, bridge);
	}
	if (!in.bridge_lines.empty()) draw_segments(in.bridge_lines, in.bridge_thickness, bridge);
	if (!in.bridge_layer.empty()) {
		ImageF placed;
		place_centered(w, h, in.bridge_layer, placed);
		add_bridge(bridge, placed);
	}
	f.reach = shape;  // 塗りが通れる所
	add_bridge(f.reach, bridge);
	speed_from_alpha(f.reach, in.border, f.speed);
	tm.add("橋", ms_since(t0));

	map_task.get();
	apply_speed_map(f.speed, m, in.map_influence);

	// 確認表示用の half
	t0 = Clock::now();
	f.shape_half.resize(n);
	f.bridge_half.resize(n);
	f.map_half.clear();
	if (!m.empty()) f.map_half.resize(n);
	parallel_for(h, threads, [&](int y0, int y1) {
		const size_t e = static_cast<size_t>(y1) * static_cast<size_t>(w);
		for (size_t i = static_cast<size_t>(y0) * static_cast<size_t>(w); i < e; i++) {
			f.shape_half[i] = float_to_half(std::clamp(shape.pixels[i], 0.0f, 1.0f));
			f.bridge_half[i] = float_to_half(std::clamp(bridge.pixels[i], 0.0f, 1.0f));
			if (!m.empty()) f.map_half[i] = float_to_half(std::clamp(m.pixels[i], 0.0f, 1.0f));
		}
	});
	tm.add("確認表示", ms_since(t0));
	geom_task.get();
}

void compute_from_field(const ArrivalInput& in, const ArrivalField& f, ArrivalOutput& out, int threads) {
	threads = std::max(threads, 1);
	const int w = in.alpha.width, h = in.alpha.height;
	const size_t n = in.alpha.pixels.size();
	out.timings.clear();
	Timings tm(out.timings);

	// 始点：ノイズ・レイヤーはピクセルごと、点は通れる所へ動かす
	auto t0 = Clock::now();
	ImageF initial, strength;
	std::vector<Source> sources;
	out.moved = 0;
	if (in.source == SourceKind::Noise) {
		noise_seeds(w, h, in.noise, in.sec_to_t, initial, strength);
	} else if (in.source == SourceKind::Layer && !in.layer_value.empty()) {
		layer_seeds(w, h, in.layer_value, initial, strength);
	} else if (in.source == SourceKind::Points) {
		strength = ImageF(w, h, 0.0f);
		for (Source src : in.points) {
			const double r = src.radius;
			if (snap_to_opaque(f.reach, src.x, src.y)) out.moved++;
			sources.push_back(src);
			mark_disk(strength, src.x, src.y, std::max(r, 1.0));
		}
	}
	tm.add("始点", ms_since(t0));

	t0 = Clock::now();
	ImageF t;
	out.fmm = fast_marching(f.speed, sources, t, initial.empty() ? nullptr : &initial);
	tm.add("FMM", ms_since(t0));

	// 形の外の T を延ばす（もう1回 FMM）と、T を詰める作業を並べて動かす
	ImageF ext;
	auto ext_task = run_task(threads, [&] {
		if (!(in.extend_px > 0.0) || !f.has_geom) return;
		const auto t1 = Clock::now();
		extend_outside(in.alpha, t, ext, &f.sd, static_cast<float>(in.extend_px));
		tm.add("外へ延ばす", ms_since(t1));
	});
	t0 = Clock::now();
	pack_arrival(t, f.speed, out.packed, &strength, threads);
	out.visible_t_max = visible_t_max(in.alpha, t);
	out.visible_t_min = visible_t_min(in.alpha, t);
	tm.add("詰める", ms_since(t0));
	ext_task.get();

	t0 = Clock::now();
	out.geom_half.clear();
	if (f.has_geom) out.geom_half.resize(n * 4);
	parallel_for(f.has_geom ? h : 0, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = f.sd.index(x, y);
				uint16_t* g = &out.geom_half[i * 4];
				g[0] = float_to_half(f.sd.pixels[i]);
				g[1] = float_to_half(f.gx.pixels[i]);
				g[2] = float_to_half(f.gy.pixels[i]);
				float delta = 0.0f;
				if (!ext.empty() && f.sd.pixels[i] > 0.0f && f.sd.pixels[i] < kNoShape) {
					const size_t j = f.sd.index(std::clamp(x + f.gx.pixels[i], 0, w - 1), std::clamp(y + f.gy.pixels[i], 0, h - 1));
					if (ext.pixels[i] != kNever && t.pixels[j] != kNever) delta = std::max(ext.pixels[i] - t.pixels[j], 0.0f);
				}
				g[3] = float_to_half(delta);
			}
		}
	});
	if (f.has_geom) tm.add("形の距離を詰める", ms_since(t0));
}

void compute_arrival(const ArrivalInput& in, ArrivalField& field, ArrivalOutput& out, int threads) {
	compute_field(in, field, threads);
	compute_from_field(in, field, out, threads);
}

size_t field_bytes(const ArrivalField& f) {
	return (f.speed.pixels.size() + f.reach.pixels.size() + f.sd.pixels.size()) * sizeof(float) +
		   (f.gx.pixels.size() + f.gy.pixels.size() + f.map_half.size() + f.shape_half.size() + f.bridge_half.size()) * sizeof(uint16_t);
}

size_t arrival_bytes(const ArrivalOutput& out) { return (out.packed.data.size() + out.geom_half.size()) * sizeof(uint16_t); }

} // namespace af2
