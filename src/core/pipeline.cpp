#include "core/pipeline.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <mutex>
#include <system_error>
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
	if (threads > 1) {
		try {
			return std::async(std::launch::async, f);
		} catch (const std::system_error&) {
			// スレッドを作れないときは呼んだ所で動かす（落ちないように）
		}
	}
	f();
	std::promise<void> p;
	p.set_value();
	return p.get_future();
}

// 計算解像度に合わせて、形に関係する入力を縮小・拡大する（px の設定も倍率を掛ける）
ArrivalInput scaled_field_input(const ArrivalInput& in, double r, int threads) {
	ArrivalInput lo;
	const int w = scaled_size(in.alpha.width, r), h = scaled_size(in.alpha.height, r);
	lo.alpha = resize_image(in.alpha, w, h, threads);
	if (!in.luma.empty()) lo.luma = resize_image(in.luma, w, h, threads);
	if (!in.wall.empty()) lo.wall = resize_image(in.wall, w, h, threads);
	if (!in.map_image.empty()) lo.map_image = resize_image(in.map_image, w, h, threads);
	lo.border = in.border;
	lo.border_expand = in.border_expand * r;
	lo.bridge_auto = in.bridge_auto;
	lo.bridge_max_distance = in.bridge_max_distance * r;
	lo.bridge_thickness = std::max(in.bridge_thickness * r, 1.0);
	for (const auto& g : in.bridge_lines) lo.bridge_lines.push_back(Segment{ g.x0 * r, g.y0 * r, g.x1 * r, g.y1 * r });
	if (!in.bridge_layer.empty())
		lo.bridge_layer = resize_image(in.bridge_layer, scaled_size(in.bridge_layer.width, r), scaled_size(in.bridge_layer.height, r));
	lo.map_border = in.map_border;
	lo.map_flow = in.map_flow;
	lo.map_turbulence = in.map_turbulence;
	lo.border_slow = BorderSlowParams{ in.border_slow.blur * r, in.border_slow.erode * r };
	lo.flow = in.flow;
	lo.flow.smoothness *= r;
	lo.flow.inset *= r;
	lo.turbulence = in.turbulence;
	lo.turbulence.scale *= r;
	if (!in.map_layer.empty())
		lo.map_layer = resize_image(in.map_layer, scaled_size(in.map_layer.width, r), scaled_size(in.map_layer.height, r));
	lo.map_influence = in.map_influence;
	lo.outline_first = in.outline_first;
	lo.outline_width = in.outline_width * r;
	lo.split_parts = in.split_parts;
	lo.part_gap = in.part_gap * r;
	return lo;
}

// 0〜1 の画像を half にする（大きさが違えば出力の大きさにする）
void to_half(const ImageF& img, int w, int h, std::vector<uint16_t>& out, int threads) {
	const ImageF src = (img.width == w && img.height == h) ? ImageF() : resize_image(img, w, h, threads);
	const ImageF& v = src.empty() ? img : src;
	out.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
	parallel_for(h, threads, [&](int y0, int y1) {
		const size_t e = static_cast<size_t>(y1) * static_cast<size_t>(w);
		for (size_t i = static_cast<size_t>(y0) * static_cast<size_t>(w); i < e; i++)
			out[i] = float_to_half(std::clamp(v.pixels[i], 0.0f, 1.0f));
	});
}

// 輪郭を先に（S10）。t は普通に解いた T（計算解像度）。これを次の T に置き換える：
//   1. 帯の中だけで解く（点は帯の近い所へ動かす。ほかの始点は帯の中の物だけ使い、無ければ普通の T を帯の始まりにする）
//   2. 中は、帯の T と「帯の T の最大」を inner で混ぜた値から、もう一度解く
//   3. 帯は 1 の T、中は 2 の T。どちらでも届かない所は普通の T のまま
// かたまりごと（S12）のときは、点をそのかたまりの帯へ動かし、「帯の T の最大」もかたまりごとに取る
void outline_first(const ArrivalField& f, const std::vector<Source>& sources, const ImageF& initial, double inner, ImageF& t) {
	const int w = f.speed.width, h = f.speed.height;
	const size_t n = f.speed.pixels.size();
	ImageF band_speed = f.speed;
	for (size_t i = 0; i < n; i++)
		if (f.band.pixels[i] <= 0.0f) band_speed.pixels[i] = 0.0f;
	const bool split = !f.part.empty();
	std::vector<Source> band_sources;
	if (split) {
		band_sources = part_sources(f.band, f.part, f.parts, sources);
	} else {
		for (Source src : sources) {
			snap_to_opaque(f.band, src.x, src.y);
			band_sources.push_back(src);
		}
	}
	ImageF band_initial;
	bool any_seed = false;
	if (!initial.empty()) {
		band_initial = initial;
		for (size_t i = 0; i < n; i++) {
			if (f.band.pixels[i] <= 0.0f) band_initial.pixels[i] = kNever;
			else if (band_initial.pixels[i] != kNever) any_seed = true;
		}
	}
	if (band_sources.empty() && !any_seed) {
		// 帯に始点が無い：普通の T を帯の始まりにする（帯の中では普通と同じ T になる）
		band_initial = ImageF(w, h, kNever);
		for (size_t i = 0; i < n; i++)
			if (f.band.pixels[i] > 0.0f) band_initial.pixels[i] = t.pixels[i];
		any_seed = true;
	}
	ImageF t_band;
	fast_marching(band_speed, band_sources, t_band, any_seed ? &band_initial : nullptr, split ? &f.part : nullptr);
	std::vector<float> band_max(split ? f.parts.size() : 1, 0.0f);
	auto part_of = [&](size_t i) { return split ? static_cast<size_t>(f.part.pixels[i]) : size_t{ 0 }; };
	bool reached = false;
	for (size_t i = 0; i < n; i++)
		if (f.band.pixels[i] > 0.0f && t_band.pixels[i] != kNever) {
			float& m = band_max[part_of(i)];
			m = std::max(m, t_band.pixels[i]);
			reached = true;
		}
	if (!reached) return;
	const float k = static_cast<float>(std::clamp(inner, 0.0, 1.0));
	ImageF known(w, h, kNever);
	for (size_t i = 0; i < n; i++)
		if (f.band.pixels[i] > 0.0f && t_band.pixels[i] != kNever) known.pixels[i] = t_band.pixels[i] + (band_max[part_of(i)] - t_band.pixels[i]) * k;
	ImageF t_inner;
	fast_marching_from(f.speed, known, t_inner);
	for (size_t i = 0; i < n; i++) {
		if (f.band.pixels[i] > 0.0f && t_band.pixels[i] != kNever) t.pixels[i] = t_band.pixels[i];
		else if (f.band.pixels[i] <= 0.0f && t_inner.pixels[i] != kNever) t.pixels[i] = t_inner.pixels[i];
	}
}

} // namespace

void compute_field(const ArrivalInput& full, ArrivalField& f, int threads) {
	threads = std::max(threads, 1);
	f.width = full.alpha.width;
	f.height = full.alpha.height;
	f.scale = full.scale > 0.0 ? full.scale : 1.0;
	f.timings.clear();
	Timings tm(f.timings);
	// 計算解像度が等倍でなければ、縮小・拡大した入力で解く（形の距離だけは出力の大きさで作る）
	ArrivalInput lo;
	if (f.scale != 1.0) {
		const auto t0 = Clock::now();
		lo = scaled_field_input(full, f.scale, threads);
		tm.add("計算解像度に直す", ms_since(t0));
	}
	const ArrivalInput& in = f.scale != 1.0 ? lo : full;
	const int w = in.alpha.width, h = in.alpha.height;

	// 形の符号つき距離（入力のアルファだけで決まるので、最初に別のスレッドで始める）
	f.has_geom = full.need_geom || full.extend_px > 0.0;
	f.sd = ImageF();
	f.gx = Image<int16_t>();
	f.gy = Image<int16_t>();
	f.soft = ImageF();
	auto geom_task = run_task(threads, [&] {
		if (!f.has_geom) return;
		const auto t0 = Clock::now();
		shape_geometry(full.alpha, f.sd, f.gx, f.gy, std::max(threads / 2, 1));
		if (full.need_soft_edge) smooth_edge_offset(full.alpha, f.soft, std::max(threads / 2, 1));
		tm.add("形の距離", ms_since(t0));
	});

	f.wall = full.wall;

	// 境界の拡張
	auto t0 = Clock::now();
	ImageF shape = in.alpha;
	if (!in.wall.empty())  // 線画の線は境界（形から抜く）
		for (size_t i = 0; i < shape.pixels.size(); i++) shape.pixels[i] *= 1.0f - std::clamp(in.wall.pixels[i], 0.0f, 1.0f);
	expand_border(shape, in.border_expand, threads);
	tm.add("境界の拡張", ms_since(t0));

	// 速度マップ（形だけで決まる。橋と並べて動かす）
	const bool any_map = in.map_border || in.map_flow || in.map_turbulence || !in.map_layer.empty() || !in.map_image.empty();
	const int map_threads = std::max(threads / 2, 1);
	const int bridge_threads = any_map || f.has_geom ? map_threads : threads;  // 並べて動く物が無ければ全部使う
	ImageF m;
	auto map_task = run_task(any_map ? threads : 1, [&] {
		if (!any_map) return;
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
			turbulence_map(w, h, in.turbulence, map, map_threads);
			multiply_into(m, map);
		}
		if (!in.map_layer.empty()) {
			layer_map(w, h, in.map_layer, map);
			multiply_into(m, map);
		}
		if (!in.map_image.empty()) multiply_into(m, in.map_image);
		tm.add("速度マップ", ms_since(t1));
	});

	// 橋（自動・線・レイヤー）。橋は A に足すだけで、見た目には出ない
	t0 = Clock::now();
	ImageF bridge(w, h, 0.0f);
	f.bridges = AutoBridgeStats{};
	if (in.split_parts ? in.part_gap > 0.0 : in.bridge_auto) {
		std::vector<Segment> segs;
		f.bridges = auto_bridges(shape, in.split_parts ? in.part_gap : in.bridge_max_distance, segs, bridge_threads);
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

	// かたまりごと（S12）：通れる所のつながりに番号をつける
	f.part = Image<int32_t>();
	f.parts.clear();
	if (in.split_parts) {
		t0 = Clock::now();
		split_parts(f.reach, f.part, f.parts, threads);
		tm.add("かたまり", ms_since(t0));
	}

	// 輪郭を先に（S10）：通れる所の縁から太さ px までを帯にする
	f.band = ImageF();
	if (in.outline_first) {
		t0 = Clock::now();
		Image<uint8_t> inside(w, h, 0);
		for (size_t i = 0; i < inside.pixels.size(); i++) inside.pixels[i] = f.reach.pixels[i] > 0.5f ? 1 : 0;
		ImageF dist;
		distance_to_outside(inside, dist, threads);
		f.band = ImageF(w, h, 0.0f);
		const float limit = static_cast<float>(std::max(in.outline_width, 1.0));
		for (size_t i = 0; i < dist.pixels.size(); i++) f.band.pixels[i] = inside.pixels[i] && dist.pixels[i] <= limit ? 1.0f : 0.0f;
		tm.add("輪郭の帯", ms_since(t0));
	}

	map_task.get();
	apply_speed_map(f.speed, m, in.map_influence, threads);

	// 確認表示用の half（出力の大きさ）。表示・下地で使うときだけ作る
	f.shape_half.clear();
	f.bridge_half.clear();
	f.map_half.clear();
	if (full.need_view) {
		t0 = Clock::now();
		to_half(shape, f.width, f.height, f.shape_half, threads);
		to_half(bridge, f.width, f.height, f.bridge_half, threads);
		if (!m.empty()) to_half(m, f.width, f.height, f.map_half, threads);
		tm.add("確認表示", ms_since(t0));
	}
	geom_task.get();
}

void compute_from_field(const ArrivalInput& in, const ArrivalField& f, ArrivalOutput& out, int threads) {
	threads = std::max(threads, 1);
	const int w = in.alpha.width, h = in.alpha.height;
	const size_t n = in.alpha.pixels.size();
	out.timings.clear();
	Timings tm(out.timings);

	// 始点：ノイズ・レイヤーはピクセルごと、点は通れる所へ動かす。計算解像度の大きさで作る（T も倍率を掛けた px）
	auto t0 = Clock::now();
	const double r = f.scale;
	const int cw = f.speed.width, ch = f.speed.height;
	ImageF initial, strength;
	std::vector<Source> sources;
	out.moved = 0;
	// 始点を画像の値で決めるときの、形（計算解像度の大きさ）
	auto shape_alpha = [&] { return r == 1.0 ? in.alpha : resize_image(in.alpha, cw, ch, threads); };
	const bool split = !f.part.empty();	 // かたまりごと（S12）
	if (in.source == SourceKind::Noise) {
		NoiseSeedParams np = in.noise;
		np.scale *= r;
		np.offset_x *= r;
		np.offset_y *= r;
		auto sec_to_t = [&](double sec) { return in.sec_to_t(sec) * r; };
		noise_seeds(shape_alpha(), np, sec_to_t, initial, strength, threads);
	} else if (in.source == SourceKind::Layer && !in.layer_value.empty()) {
		const ImageF lv = r == 1.0 ? in.layer_value
								   : resize_image(in.layer_value, scaled_size(in.layer_value.width, r), scaled_size(in.layer_value.height, r));
		layer_seeds(cw, ch, lv, initial, strength);
	} else if (in.source == SourceKind::Brightness && !in.source_value.empty()) {
		const ImageF sv = r == 1.0 ? in.source_value : resize_image(in.source_value, cw, ch, threads);
		auto sec_to_t = [&](double sec) { return in.sec_to_t(sec) * r; };
		value_seeds(sv, shape_alpha(), in.value_duration, in.value_contrast, in.value_invert, sec_to_t, initial, strength);
	} else if (in.source == SourceKind::Edge) {
		edge_seeds(f.reach, in.edge_mode, in.edge_angle, initial, strength, split);
	} else if (in.source == SourceKind::Points) {
		strength = ImageF(cw, ch, 0.0f);
		std::vector<Source> scaled = in.points;
		for (Source& src : scaled) {
			src.x *= r;
			src.y *= r;
			src.radius *= r;
			src.t0 *= r;
		}
		if (split) {
			sources = part_sources(f.reach, f.part, f.parts, scaled);
		} else {
			for (Source src : scaled) {
				if (snap_to_opaque(f.reach, src.x, src.y)) out.moved++;
				sources.push_back(src);
			}
		}
		for (const Source& src : sources) mark_disk(strength, src.x, src.y, std::max(src.radius, 1.0));
	}
	if (split && !initial.empty()) {
		// ノイズなどの始点が無いかたまりは、真ん中から始める
		const std::vector<int> empty = parts_without_seed(initial, f.part, static_cast<int>(f.parts.size()));
		if (!empty.empty()) {
			const std::vector<Source> center = part_sources(f.reach, f.part, f.parts, { Source{ 0.0, 0.0, 1.0, 0.0 } });
			for (const Source& src : center)
				if (std::binary_search(empty.begin(), empty.end(), src.part)) sources.push_back(src);
		}
	}
	tm.add("始点", ms_since(t0));

	t0 = Clock::now();
	ImageF t;
	out.fmm = fast_marching(f.speed, sources, t, initial.empty() ? nullptr : &initial, split ? &f.part : nullptr);
	tm.add("FMM", ms_since(t0));
	if (!f.band.empty()) {
		t0 = Clock::now();
		// かたまりごとのときは、点の位置（かたまりの中心から）で渡す
		std::vector<Source> points = sources;
		if (split) {
			points.clear();
			if (in.source == SourceKind::Points)
				for (Source src : in.points) points.push_back(Source{ src.x * r, src.y * r, src.radius * r, src.t0 * r });
		}
		outline_first(f, points, initial, in.outline_inner, t);
		out.fmm.t_max = 0.0f;
		for (float v : t.pixels)
			if (v != kNever) out.fmm.t_max = std::max(out.fmm.t_max, v);
		tm.add("輪郭を先に", ms_since(t0));
	}
	// 計算解像度が等倍でなければ、T・F・始点の強さを出力の大きさに戻す（T は px を出力に直す）
	ImageF speed_full;
	if (r != 1.0) {
		t0 = Clock::now();
		t = resize_arrival(t, w, h, static_cast<float>(1.0 / r), threads);
		speed_full = resize_image(f.speed, w, h, threads);
		strength = resize_image(strength, w, h, threads);
		out.fmm.t_max = static_cast<float>(out.fmm.t_max / r);
		tm.add("出力の大きさに戻す", ms_since(t0));
	}
	// かたまりの番号を出力の大きさにする（いちばん近いピクセルを読む）
	Image<int32_t> part_full;
	out.parts = f.parts;
	if (split && r != 1.0) {
		part_full = Image<int32_t>(w, h);
		for (int y = 0; y < h; y++) {
			const int sy = std::min(static_cast<int>((y + 0.5) * ch / h), ch - 1);
			for (int x = 0; x < w; x++) part_full.at(x, y) = f.part.at(std::min(static_cast<int>((x + 0.5) * cw / w), cw - 1), sy);
		}
		for (Part& p : out.parts) p = Part{ p.x0 / r, p.y0 / r, p.x1 / r, p.y1 / r, p.area / (r * r) };
	}
	const Image<int32_t>* part = !split ? nullptr : r != 1.0 ? &part_full : &f.part;

	if (!f.wall.empty()) {
		t0 = Clock::now();
		fill_walls(in.alpha, f.wall, t, part);
		tm.add("線を埋める", ms_since(t0));
	}

	// 薄い縁と、離れた薄い点（S12）
	t0 = Clock::now();
	ImageF speed_settled;
	const ImageF& speed_out = r != 1.0 ? speed_full : f.speed;
	settle_faint(in.alpha, speed_out, t, speed_settled, in.split_parts || in.bridge_auto, in.split_parts ? 0.0 : in.bridge_max_distance, part,
				 threads);
	const ImageF& speed = speed_settled.empty() ? speed_out : speed_settled;
	tm.add("薄い縁", ms_since(t0));

	// 形の外の T を延ばす（もう1回 FMM）と、T を詰める作業を並べて動かす
	ImageF ext;
	auto ext_task = run_task(threads, [&] {
		if (!(in.extend_px > 0.0) || !f.has_geom) return;
		const auto t1 = Clock::now();
		extend_outside(in.alpha, t, ext, &f.sd, static_cast<float>(in.extend_px));
		tm.add("外へ延ばす", ms_since(t1));
	});
	t0 = Clock::now();
	pack_arrival(t, speed, out.packed, &strength, threads, &in.alpha, in.pack_parts ? part : nullptr);
	out.visible = visible_range(in.alpha, t, speed, threads);
	out.part_visible.clear();
	if (part) out.part_visible = part_visible_ranges(in.alpha, t, speed, *part, static_cast<int>(out.parts.size()));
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
				float delta = !f.soft.empty() && f.sd.pixels[i] < 0.0f ? f.soft.pixels[i] : 0.0f;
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
	return (f.speed.pixels.size() + f.reach.pixels.size() + f.sd.pixels.size() + f.soft.pixels.size() + f.wall.pixels.size() + f.band.pixels.size()) * sizeof(float) +
		   f.part.pixels.size() * sizeof(int32_t) + (f.gx.pixels.size() + f.gy.pixels.size() + f.map_half.size() + f.shape_half.size() + f.bridge_half.size()) * sizeof(uint16_t);
}

size_t arrival_bytes(const ArrivalOutput& out) { return (out.packed.data.size() + out.geom_half.size()) * sizeof(uint16_t); }

} // namespace af2
