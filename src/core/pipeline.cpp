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
	keep_specks(in.alpha, lo.alpha, threads);
	if (!in.luma.empty()) lo.luma = resize_image(in.luma, w, h, threads);
	if (!in.wall.empty()) lo.wall = resize_image(in.wall, w, h, threads);
	if (!in.map_image.empty()) lo.map_image = resize_image(in.map_image, w, h, threads);
	lo.alpha_peak = in.alpha_peak;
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
	lo.turbulence_frames = in.turbulence_frames;
	for (auto& f : lo.turbulence_frames) f.params.scale *= r;
	lo.map_frames = in.map_frames;
	for (auto& f : lo.map_frames) {
		f.border = BorderSlowParams{ f.border.blur * r, f.border.erode * r };
		f.flow.smoothness *= r;
		f.flow.inset *= r;
	}
	lo.move_border = in.move_border;
	lo.move_flow = in.move_flow;
	lo.influence_frames = in.influence_frames;
	if (!in.map_layer.empty() && in.map_poses.empty())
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
// placed：帯の中に置いてある始点（動きの跡。S15）。あれば sources の代わりに使う
void outline_first(const ArrivalField& f, const std::vector<Source>& sources, const std::vector<Source>* placed, const ImageF& initial, double inner, ImageF& t) {
	const int w = f.speed.width, h = f.speed.height;
	const size_t n = f.speed.pixels.size();
	ImageF band_speed = f.speed;
	for (size_t i = 0; i < n; i++)
		if (f.band.pixels[i] <= 0.0f) band_speed.pixels[i] = 0.0f;
	const bool split = !f.part.empty();
	std::vector<Source> band_sources;
	if (placed) {
		band_sources = *placed;
	} else if (split) {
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
	fast_marching(band_speed, band_sources, t_band, any_seed ? &band_initial : nullptr, split ? &f.part : nullptr, f.motion.get(), f.touching);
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
	fast_marching_from(f.speed, known, t_inner, f.motion.get(), f.touching ? &f.part : nullptr);
	for (size_t i = 0; i < n; i++) {
		if (f.band.pixels[i] > 0.0f && t_band.pixels[i] != kNever) t.pixels[i] = t_band.pixels[i];
		else if (f.band.pixels[i] <= 0.0f && t_inner.pixels[i] != kNever) t.pixels[i] = t_inner.pixels[i];
	}
}

// 進行度・時間の進め方で動きの跡を解く（S15）。跡の時刻は「100%の t」の割合なので、100%の t = T の最大 + soft になるまで繰り返す。
// T の最大は full と一緒に増える（傾きは1より小さい）ので、直前の2回から傾きを見て進める
template <typename Solve>
std::vector<double> solve_full(const ArrivalInput& in, const ArrivalField& f, int parts, const Image<int32_t>* part, const ImageF& t, Solve&& solve) {
	const size_t n = static_cast<size_t>(std::max(parts, 1));
	const double start = std::hypot(in.alpha.width, in.alpha.height) + in.trail_soft;
	// full を増やすと T の最大も増える（傾き0〜1）。そのため、答えは lower と upper の間にある
	std::vector<double> full(n, start), before(n, 0.0), before_need(n, 0.0), lower(n, 1.0), upper(n, 1e6);
	constexpr int kSteps = 8;
	for (int step = 0; step < kSteps; step++) {
		solve(full);
		std::vector<double> need(n, 0.0);
		for (size_t i = 0; i < t.pixels.size(); i++) {
			if (f.reach.pixels[i] < 0.5f || t.pixels[i] == kNever) continue;
			double& m = need[part ? static_cast<size_t>(part->pixels[i]) : 0];
			m = std::max(m, static_cast<double>(t.pixels[i]));
		}
		double error = 0.0;
		std::vector<double> next(n);
		for (size_t p = 0; p < n; p++) {
			need[p] = std::max(need[p] / f.scale + in.trail_soft, 1.0);
			error = std::max(error, std::abs(need[p] - full[p]) / need[p]);
			const bool above = need[p] <= full[p];
			if (above) upper[p] = std::min(upper[p], need[p]);
			else lower[p] = std::max(lower[p], need[p]);
			// 答えの同じ側に2回いたときだけ、傾きから先を読む
			double slope = 0.0;
			if (step > 0 && above == (before_need[p] <= before[p]) && std::abs(full[p] - before[p]) > 1e-3)
				slope = std::clamp((need[p] - before_need[p]) / (full[p] - before[p]), 0.0, 0.9);
			next[p] = std::clamp(full[p] + (need[p] - full[p]) / (1.0 - slope), lower[p], std::max(lower[p], upper[p]));
		}
		if (error < 0.002 || step == kSteps - 1) break;	 // 最後の full で解いた T を使う
		before = full;
		before_need = need;
		full = next;
	}
	return full;
}

// 移動のある「境界で減速」「形に沿う流れ」を、時刻ごとに作る（S17）。距離は、同じ形なら使い回す
void moving_shape_maps(const ImageF& shape, const ArrivalInput& in, bool border, bool flow, SpeedMotion& motion, int threads) {
	const size_t n = shape.pixels.size();
	// 全部で約160MBまで。多いときは間を抜く（最初と最後は残す）
	const size_t most = std::clamp<size_t>(static_cast<size_t>(80e6 / static_cast<double>(std::max<size_t>(n, 1))), 4, in.map_frames.size() + 4);
	std::vector<const MapFrame*> keys;
	const size_t have = in.map_frames.size(), take = std::min(have, most);
	for (size_t i = 0; i < take; i++) keys.push_back(&in.map_frames[take > 1 ? i * (have - 1) / (take - 1) : 0]);
	ImageF depth;
	if (border) shape_depth(shape, depth, threads);
	FlowShape flow_base;
	std::vector<Image<uint16_t>> maps;
	std::vector<TrailTime> at;
	const FlowParams* last = nullptr;
	for (const MapFrame* key : keys) {
		ImageF map, part;
		if (border) {
			border_slow_from(depth, key->border, part, threads);
			multiply_into(map, part);
		}
		if (flow) {
			const bool same = last && last->threshold == key->flow.threshold && (key->flow.outline == Outline::Alpha || last->smoothness == key->flow.smoothness);
			if (!same) flow_shape(shape, in.luma, key->flow, flow_base, threads);
			last = &key->flow;
			flow_from(flow_base, key->flow, part);
			multiply_into(map, part);
		}
		Image<uint16_t> packed(shape.width, shape.height);
		for (size_t i = 0; i < n; i++) packed.pixels[i] = static_cast<uint16_t>(std::clamp(map.pixels[i], 0.0f, 1.0f) * 65535.0f + 0.5f);
		maps.push_back(std::move(packed));
		at.push_back(key->at);
	}
	motion.set_maps(at, std::move(maps));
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
	// 乱流ノイズに移動があるとき（S15）は、時間で変わらない分と分けて持つ
	// S17：境界で減速・形に沿う流れ・レイヤー・影響度の移動も同じ
	const bool any_map = in.map_border || in.map_flow || in.map_turbulence || !full.map_layer.empty() || !in.map_image.empty();
	const bool move_turbulence = in.map_turbulence && in.turbulence_frames.size() >= 2;
	const bool move_border = in.map_border && in.move_border, move_flow = in.map_flow && in.move_flow;
	const bool move_layer = !full.map_layer.empty() && !full.map_poses.empty();
	const bool moving = any_map && (move_turbulence || move_border || move_flow || move_layer || in.influence_frames.size() >= 2);
	const int map_threads = std::max(threads / 2, 1);
	const int bridge_threads = any_map || f.has_geom ? map_threads : threads;  // 並べて動く物が無ければ全部使う
	ImageF m;
	auto map_task = run_task(any_map ? threads : 1, [&] {
		if (!any_map) return;
		const auto t1 = Clock::now();
		ImageF map;
		if (in.map_border && !move_border) {
			border_slow_map(shape, in.border_slow, map, map_threads);
			multiply_into(m, map);
		}
		if (in.map_flow && !move_flow) {
			flow_map(shape, in.luma, in.flow, map, map_threads);
			multiply_into(m, map);
		}
		if (in.map_turbulence && !move_turbulence) {
			turbulence_map(w, h, in.turbulence, map, map_threads);
			multiply_into(m, map);
		}
		if (!in.map_layer.empty() && !move_layer) {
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
	const bool by_color = in.split_parts && full.part_split != PartSplit::Apart && full.color.pixels.size() == full.alpha.pixels.size();
	if (in.split_parts ? in.part_gap > 0.0 && !by_color : in.bridge_auto) {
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
	bridge_corners(shape, in.wall, bridge);
	// 線とレイヤーの橋は、形に触れていない所を使わない（境界の強さが100%でないときは、どこでも通れるのでそのまま）
	if (in.border >= 1.0 && (!in.bridge_lines.empty() || !in.bridge_layer.empty())) drop_loose_bridge(shape, bridge);
	f.reach = shape;  // 塗りが通れる所
	add_bridge(f.reach, bridge);
	if (in.alpha_peak < 1.0) {
		ImageF open = shape;
		for (float& a : open.pixels) a *= static_cast<float>(in.alpha_peak);
		add_bridge(open, bridge);
		speed_from_alpha(open, in.border, f.speed);
	} else {
		speed_from_alpha(f.reach, in.border, f.speed);
	}
	tm.add("橋", ms_since(t0));

	// かたまりごと（S12）：通れる所のつながりに番号をつける
	f.part = Image<int32_t>();
	f.parts.clear();
	f.loose.clear();
	f.touching = by_color;
	if (in.split_parts) {
		t0 = Clock::now();
		if (by_color) {
			// 色の境目で分ける（S16）
			Image<int32_t> label;
			color_regions(full.color, full.alpha, full.part_color, label, threads);
			split_color_parts(f.reach, label, full.color, full.part_min_area * f.scale * f.scale, f.part, f.parts, f.loose, threads);
			if (full.part_split == PartSplit::SameColor) group_same_color(f.parts, full.part_color);
		} else {
			split_parts(f.reach, f.part, f.parts, f.loose, threads);
			if (!full.color.empty()) measure_part_colors(f.reach, f.part, full.color, f.parts);
		}
		tm.add("かたまり", ms_since(t0));
	}

	// 輪郭を先に（S10）：通れる所の縁から太さ px までを帯にする
	f.band = ImageF();
	if (in.outline_first) {
		t0 = Clock::now();
		Image<uint8_t> inside(w, h, 0);
		for (size_t i = 0; i < inside.pixels.size(); i++) inside.pixels[i] = f.reach.pixels[i] > 0.5f ? 1 : 0;
		Image<uint8_t> shape_inside;
		if (f.touching) {
			// 色の境目（番号が変わる所の片側1px）も縁にする
			shape_inside = inside;
			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++)
					if ((x > 0 && f.part.at(x, y) != f.part.at(x - 1, y)) || (y > 0 && f.part.at(x, y) != f.part.at(x, y - 1))) inside.at(x, y) = 0;
		}
		ImageF dist;
		distance_to_outside(inside, dist, threads);
		f.band = ImageF(w, h, 0.0f);
		const float limit = static_cast<float>(std::max(in.outline_width, 1.0));
		for (size_t i = 0; i < dist.pixels.size(); i++) f.band.pixels[i] = inside.pixels[i] && dist.pixels[i] <= limit ? 1.0f : 0.0f;
		for (size_t i = 0; i < shape_inside.pixels.size(); i++)
			if (shape_inside.pixels[i] && !inside.pixels[i]) f.band.pixels[i] = 1.0f;
		tm.add("輪郭の帯", ms_since(t0));
	}

	map_task.get();
	f.motion.reset();
	f.map_fixed = ImageF();
	if (moving) {
		t0 = Clock::now();
		f.motion = std::make_shared<SpeedMotion>(w, h, move_turbulence ? in.turbulence_frames : std::vector<TurbulenceFrame>(), in.map_influence, threads);
		if (in.influence_frames.size() >= 2) f.motion->set_influence(in.influence_frames);
		if (move_layer) f.motion->set_layer(full.map_layer, full.map_poses, h, f.scale);
		if (move_border || move_flow) moving_shape_maps(shape, in, move_border, move_flow, *f.motion, threads);
		f.map_fixed = m;
		if (full.need_view) {  // 確認表示は、今のフレームの模様
			ImageF now;
			if (move_turbulence) {
				turbulence_map(w, h, in.turbulence, now, threads);
				multiply_into(m, now);
			}
			if (move_border) {
				border_slow_map(shape, in.border_slow, now, threads);
				multiply_into(m, now);
			}
			if (move_flow) {
				flow_map(shape, in.luma, in.flow, now, threads);
				multiply_into(m, now);
			}
			if (move_layer && full.map_place.on) multiply_into(m, place_value(full.map_layer, full.map_place, w, h, 1.0f, threads, f.scale));
		}
		tm.add("動く速度マップ", ms_since(t0));
	} else {
		apply_speed_map(f.speed, m, in.map_influence, threads);
	}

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
	auto shape_alpha = [&] {
		if (r == 1.0) return in.alpha;
		ImageF lo = resize_image(in.alpha, cw, ch, threads);
		keep_specks(in.alpha, lo, threads);
		return lo;
	};
	const bool split = !f.part.empty();	 // かたまりごと（S12）
	// 始点の設定やレイヤーに移動があるとき（S17）は、始まる時刻を solve の中で作る
	SeedTrail seed_trail;
	ImageF seed_shape, seed_value;
	const Image<int32_t>* seed_part = split ? &f.part : nullptr;
	const bool moving_seed = in.seed_frames.size() >= 2;
	if (in.source == SourceKind::Noise && moving_seed) {
		seed_shape = shape_alpha();
		seed_trail = noise_trail(seed_shape, in.seed_frames, r, in.sec_to_t, seed_part, threads);
	} else if (in.source == SourceKind::Brightness && moving_seed && !in.source_value.empty()) {
		seed_shape = shape_alpha();
		seed_value = r == 1.0 ? in.source_value : resize_image(in.source_value, cw, ch, threads);
		seed_trail = value_trail(seed_value, seed_shape, in.value_invert, in.seed_frames, r, in.sec_to_t, seed_part, threads);
	} else if (in.source == SourceKind::Edge && moving_seed && in.edge_mode == EdgeMode::Direction) {
		seed_trail = edge_trail(f.reach, in.seed_frames, r, seed_part, f.touching);
	} else if (in.source == SourceKind::Layer && !in.source_poses.empty() && !in.layer_value.empty()) {
		seed_trail = layer_trail(cw, ch, in.layer_value, in.source_poses, r, seed_part, threads);
	} else if (in.source == SourceKind::Noise) {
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
		edge_seeds(f.reach, in.edge_mode, in.edge_angle, initial, strength, split, f.touching ? &f.part : nullptr);
	} else if (in.source == SourceKind::Points) {
		strength = ImageF(cw, ch, 0.0f);
		std::vector<Source> scaled = in.trails.empty() ? in.points : std::vector<Source>();
		for (Source& src : scaled) {
			src.x *= r;
			src.y *= r;
			src.radius *= r;
			src.t0 *= r;
		}
		if (!in.trails.empty()) {
			// 動きの跡（S15）は、100%の t が決まってから置く（下の solve）
		} else if (split) {
			sources = part_sources(f.reach, f.part, f.parts, scaled);
		} else {
			for (Source src : scaled) {
				if (snap_to_opaque(f.reach, src.x, src.y)) out.moved++;
				sources.push_back(src);
			}
		}
		for (const Source& src : sources) mark_disk(strength, src.x, src.y, std::max(src.radius, 1.0));
	}
	if (seed_trail.solve) {
		seed_trail.solve(std::vector<double>(std::max<size_t>(f.parts.size(), 1), 1.0), initial);
		strength = std::move(seed_trail.strength);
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
	if (in.source != SourceKind::Layer || !in.layer_value.empty()) sources.insert(sources.end(), f.loose.begin(), f.loose.end());
	tm.add("始点", ms_since(t0));

	// 動きの跡（S15）：計算解像度の px に直す
	std::vector<Trail> trails = in.trails;
	for (Trail& trail : trails)
		for (TrailPoint& q : trail) {
			q.x *= r;
			q.y *= r;
			q.radius *= r;
			q.t *= r;
			q.u *= r;  // full（出力の px）に掛けて、計算解像度の t にする
		}
	const bool trailing = in.source == SourceKind::Points && !trails.empty();
	const Image<int32_t>* calc_part = split ? &f.part : nullptr;
	if (f.motion) {
		f.motion->set_fixed(&f.map_fixed);
		f.motion->set_part(calc_part);
	}
	ImageF t;
	// 始点から T を解く。full：100%の t（出力の px、かたまりごと）
	auto solve = [&](const std::vector<double>& full) {
		t0 = Clock::now();
		if (trailing) {
			out.moved = 0;
			sources = trail_sources(f.reach, trails, full, calc_part, f.parts, &out.moved);
			sources.insert(sources.end(), f.loose.begin(), f.loose.end());
		}
		if (seed_trail.solve) seed_trail.solve(full, initial);
		if (f.motion) f.motion->set_full(full, r);
		out.fmm = fast_marching(f.speed, sources, t, initial.empty() ? nullptr : &initial, calc_part, f.motion.get(), f.touching);
		tm.add("FMM", ms_since(t0));
		if (f.band.empty()) return;
		t0 = Clock::now();
		// かたまりごとのときは、点の位置（かたまりの中心から）で渡す
		std::vector<Source> points = sources, placed;
		if (trailing) {
			placed = trail_sources(f.band, trails, full, calc_part, f.parts);
		} else if (split) {
			points.clear();
			if (in.source == SourceKind::Points)
				for (Source src : in.points) points.push_back(Source{ src.x * r, src.y * r, src.radius * r, src.t0 * r });
		}
		outline_first(f, points, trailing ? &placed : nullptr, initial, in.outline_inner, t);
		out.fmm.t_max = 0.0f;
		for (float v : t.pixels)
			if (v != kNever) out.fmm.t_max = std::max(out.fmm.t_max, v);
		tm.add("輪郭を先に", ms_since(t0));
	};
	out.full.clear();
	if (in.trail_ratio && (trailing || seed_trail.solve || f.motion)) {
		out.full = solve_full(in, f, split ? static_cast<int>(f.parts.size()) : 1, calc_part, t, solve);
	} else {
		solve({ 1.0 });
	}
	if (trailing)
		for (const Source& src : sources) mark_disk(strength, src.x, src.y, std::max(src.radius, 1.0));
	// 計算解像度が等倍でなければ、T・F・始点の強さを出力の大きさに戻す（T は px を出力に直す）
	ImageF speed_full;
	// 動く速度マップは、先端が着いた時の速さを F にする（先端の px の計算に使う）
	ImageF speed_moved;
	if (f.motion) motion_speed(f.speed, *f.motion, t, speed_moved, threads);
	const ImageF& speed_calc = f.motion ? speed_moved : f.speed;
	// かたまりの番号を出力の大きさにする（いちばん近いピクセルを読む）
	Image<int32_t> part_full;
	out.parts = f.parts;
	if (split && r != 1.0) {
		part_full = Image<int32_t>(w, h);
		for (int y = 0; y < h; y++) {
			const int sy = std::min(static_cast<int>((y + 0.5) * ch / h), ch - 1);
			for (int x = 0; x < w; x++) part_full.at(x, y) = f.part.at(std::min(static_cast<int>((x + 0.5) * cw / w), cw - 1), sy);
		}
		for (Part& p : out.parts) {
			for (double* v : { &p.x0, &p.y0, &p.x1, &p.y1 }) *v /= r;
			p.area /= r * r;
		}
	}
	if (r != 1.0) {
		t0 = Clock::now();
		t = resize_arrival(t, w, h, static_cast<float>(1.0 / r), threads, f.touching ? &f.part : nullptr, f.touching ? &part_full : nullptr);
		speed_full = resize_image(speed_calc, w, h, threads);
		strength = resize_image(strength, w, h, threads);
		out.fmm.t_max = static_cast<float>(out.fmm.t_max / r);
		tm.add("出力の大きさに戻す", ms_since(t0));
	}
	const Image<int32_t>* part = !split ? nullptr : r != 1.0 ? &part_full : &f.part;

	ImageF speed_wall;	// 線画の線の F を直した物
	if (!f.wall.empty()) {
		t0 = Clock::now();
		speed_wall = r != 1.0 ? speed_full : speed_calc;
		fill_walls(in.alpha, f.wall, t, part, &speed_wall);
		tm.add("線を埋める", ms_since(t0));
	}

	// 薄い縁と、離れた薄い点（S12）
	t0 = Clock::now();
	ImageF speed_settled;
	const ImageF& speed_out = !speed_wall.empty() ? speed_wall : r != 1.0 ? speed_full : speed_calc;
	std::vector<std::pair<size_t, int32_t>> moved_part;
	settle_faint(in.alpha, speed_out, t, speed_settled, in.split_parts || in.bridge_auto, in.split_parts ? 0.0 : in.bridge_max_distance, part, threads,
				 &moved_part);
	if (!moved_part.empty()) {
		if (part != &part_full) part_full = *part;
		part = &part_full;
		for (const auto& [i, p] : moved_part) part_full.pixels[i] = p;
	}
	const bool moves = (trailing && std::any_of(trails.begin(), trails.end(), [](const Trail& trail) { return trail.size() > 1; })) ||
					   (seed_trail.solve && in.source == SourceKind::Layer);
	if (moves) {
		if (speed_settled.empty()) speed_settled = speed_out;
		trail_edge_speed(t, part, speed_settled, threads);
	}
	tm.add("薄い縁", ms_since(t0));

	// 手描き・かけら（S15）：T を、線が通る順・かけらごとの1つの値に置き換える
	out.extra.clear();
	out.shards = ShardMap{};
	const bool use_shards = in.shard.size > 0.0;
	if ((in.stroke_on || use_shards) && speed_settled.empty()) speed_settled = speed_out;
	StrokeInk ink;
	if (in.stroke_on) {
		t0 = Clock::now();
		const ImageF band = f.band.empty() || r == 1.0 ? f.band : resize_image(f.band, w, h, threads);
		hand_strokes(in.alpha, band, part, static_cast<int>(out.parts.size()), in.stroke, t, speed_settled, ink, threads);
		tm.add("手描き", ms_since(t0));
	}
	if (use_shards) {
		t0 = Clock::now();
		split_shards(in.alpha, part, in.shard, t, speed_settled, out.shards, threads);
		out.extra = std::move(out.shards.id);
		tm.add("かけら", ms_since(t0));
	}
	const ImageF& speed = speed_settled.empty() ? speed_out : speed_settled;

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
	if (in.stroke_on || use_shards) {
		// R・G = かけらの番号。かけらを使わないときは、2本目の線が通る T（packed と同じ詰め方）。B・A = 線の濃さ
		out.extra.resize(n * 4, 0);
		const uint16_t one = float_to_half(1.0f);
		const double inv = 1.0 / out.packed.scale;
		parallel_for(h, threads, [&](int y0, int y1) {
			for (size_t i = static_cast<size_t>(y0) * w; i < static_cast<size_t>(y1) * w; i++) {
				uint16_t* e = &out.extra[i * 4];
				e[2] = e[3] = one;
				if (!in.stroke_on) continue;
				e[3] = float_to_half(ink.last.pixels[i]);
				e[2] = use_shards ? e[3] : float_to_half(ink.first.pixels[i]);
				if (!use_shards) pack_t(ink.t_last.pixels[i] * inv, e);
			}
		});
	}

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
	return (f.speed.pixels.size() + f.reach.pixels.size() + f.sd.pixels.size() + f.soft.pixels.size() + f.wall.pixels.size() + f.band.pixels.size() + f.map_fixed.pixels.size()) * sizeof(float) + (f.motion ? f.motion->bytes() : 0) +
		   f.part.pixels.size() * sizeof(int32_t) + (f.gx.pixels.size() + f.gy.pixels.size() + f.map_half.size() + f.shape_half.size() + f.bridge_half.size()) * sizeof(uint16_t);
}

size_t arrival_bytes(const ArrivalOutput& out) { return (out.packed.data.size() + out.geom_half.size() + out.extra.size()) * sizeof(uint16_t); }

} // namespace af2
