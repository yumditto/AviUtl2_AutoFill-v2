#include "core/trail.h"

#include <algorithm>
#include <cmath>

#include "core/arrival.h"
#include "core/parallel.h"
#include "core/resample.h"

namespace af2 {

Trail connect_trail(const Trail& frames, size_t max_points) {
	Trail out;
	if (frames.empty()) return out;
	auto step_of = [](const TrailPoint& a, const TrailPoint& b) { return std::max(1.0, std::min(a.radius, b.radius) * 0.25); };
	auto move_of = [](const TrailPoint& a, const TrailPoint& b) { return std::max(std::hypot(b.x - a.x, b.y - a.y), std::abs(b.radius - a.radius)); };
	double need = 0.0;
	for (size_t i = 1; i < frames.size(); i++) need += move_of(frames[i - 1], frames[i]) / step_of(frames[i - 1], frames[i]);
	const double wide = std::max(1.0, need / std::max<double>(static_cast<double>(max_points), 1.0));
	// 始まる前（時刻が進まない間）に動いた分は数えない
	size_t first = 0;
	while (first + 1 < frames.size() && frames[first + 1].t == frames[0].t && frames[first + 1].u == frames[0].u) first++;
	out.push_back(frames[first]);
	for (size_t i = first + 1; i < frames.size(); i++) {
		const TrailPoint &a = frames[i - 1], &b = frames[i];
		const double move = move_of(a, b);
		// 止まっている間は、始まった時の1つでよい（時刻が戻る動きのときだけ足す）
		if (move <= 1e-6) {
			if (b.t < out.back().t || b.u < out.back().u) out.push_back(b);
			continue;
		}
		const int n = std::max(1, static_cast<int>(std::ceil(move / (step_of(a, b) * wide))));
		for (int k = 1; k <= n; k++) {
			const double w = static_cast<double>(k) / n;
			auto mix = [w](double p, double q) { return p + (q - p) * w; };
			out.push_back(TrailPoint{ mix(a.x, b.x), mix(a.y, b.y), mix(a.radius, b.radius), mix(a.t, b.t), mix(a.u, b.u) });
		}
	}
	return out;
}

namespace {

double full_of(const std::vector<double>& full, size_t part) { return full.empty() ? 0.0 : full[std::min(part, full.size() - 1)]; }

// 円が、通れるピクセルに触れるか
bool touches(const ImageF& mask, const Source& s, const Image<int32_t>* part) {
	const double r = std::max(s.radius, 0.0) + 0.75;
	const int x0 = std::max(0, static_cast<int>(std::floor(s.x - r))), x1 = std::min(mask.width - 1, static_cast<int>(std::floor(s.x + r)));
	const int y0 = std::max(0, static_cast<int>(std::floor(s.y - r))), y1 = std::min(mask.height - 1, static_cast<int>(std::floor(s.y + r)));
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++)
			if (mask.at(x, y) >= 0.5f && (!part || part->at(x, y) == s.part) && std::hypot(x + 0.5 - s.x, y + 0.5 - s.y) <= r) return true;
	return false;
}

} // namespace

std::vector<Source> trail_sources(const ImageF& mask, const std::vector<Trail>& trails, const std::vector<double>& full,
								  const Image<int32_t>* part, const std::vector<Part>& parts, int* moved) {
	std::vector<Source> out;
	const size_t count = part ? parts.size() : 1;
	for (const Trail& trail : trails) {
		if (trail.empty()) continue;
		// どのかたまりにも触れなかったときに使う、最初の点（かたまりの中の近い所へ動かす）
		std::vector<Source> first;
		if (part) first = part_sources(mask, *part, parts, { Source{ trail[0].x, trail[0].y, trail[0].radius, 0.0 } });
		for (size_t p = 0; p < count; p++) {
			const double f = full_of(full, p);
			const double ox = part ? parts[p].cx() : 0.0, oy = part ? parts[p].cy() : 0.0;
			bool hit = false;
			Source last;
			for (size_t k = 0; k < trail.size(); k++) {
				const TrailPoint& q = trail[k];
				Source s{ q.x + ox, q.y + oy, q.radius, q.t + q.u * f, part ? static_cast<int>(p) : -1 };
				if (k > 0) {
					// 時刻が進まない間（進行度を止めているときなど）に通った所は、次に進んだ時に塗る
					const TrailPoint& b = trail[k - 1];
					if (q.t == b.t && q.u == b.u) s.t0 += 1.0;
					s.swept = s.t0 >= last.t0;
					s.px = last.x;
					s.py = last.y;
					s.pr = last.radius;
					s.pt = last.t0;
				}
				last = s;
				const double r = std::max(s.radius, 0.0) + 1.0;
				if (s.x + r < 0.0 || s.y + r < 0.0 || s.x - r > mask.width || s.y - r > mask.height) continue;
				if (part && (s.x + r < parts[p].x0 || s.y + r < parts[p].y0 || s.x - r > parts[p].x1 || s.y - r > parts[p].y1)) continue;
				hit = hit || touches(mask, s, part);
				out.push_back(s);
			}
			if (hit) continue;
			Source s{ trail[0].x, trail[0].y, trail[0].radius };
			if (part) {
				const auto it = std::find_if(first.begin(), first.end(), [&](const Source& q) { return q.part == static_cast<int>(p); });
				if (it == first.end()) continue;
				s = *it;
			} else {
				snap_to_opaque(mask, s.x, s.y);
			}
			s.t0 = trail[0].t + trail[0].u * f;
			if (moved) (*moved)++;
			out.push_back(s);
		}
	}
	return out;
}

void trail_edge_speed(const ImageF& t, const Image<int32_t>* part, ImageF& speed, int threads) {
	const int w = t.width, h = t.height;
	constexpr float kMax = 1000.0f;
	const ImageF before = speed;
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = t.index(x, y);
				const float v = t.pixels[i], f = before.pixels[i];
				if (v == kNever || !(f > 0.0f)) continue;
				// 早い方の隣との差（FMM と同じ取り方）
				float later = kNever;  // 遅い方の隣との差の最小
				bool flat = false;	   // 同じ T の隣がある（始めの円の中）
				auto rise = [&](int ax, int ay) {
					if (ax < 0 || ay < 0 || ax >= w || ay >= h) return 0.0f;
					const size_t j = t.index(ax, ay);
					if (t.pixels[j] == kNever || (part && part->pixels[j] != part->pixels[i])) return 0.0f;
					const float d = v - t.pixels[j];
					if (d < 0.0f) later = std::min(later, -d);
					flat = flat || d == 0.0f;
					return std::max(d, 0.0f);
				};
				const float left = rise(x - 1, y), right = rise(x + 1, y), up = rise(x, y - 1), down = rise(x, y + 1);
				float g = std::hypot(std::max(left, right), std::max(up, down));
				// まわりより早い所（離れた部分に、点が最初に触れた所など）は、遅い方の隣から
				if (!(g > 0.0f) && !flat && later != kNever) g = later;
				// 普通に進む所は、傾き = 1 ÷ 速さ。点の方が速い所は、傾きがそれより小さい
				if (g > 0.0f && g * f < 0.95f) speed.pixels[i] = std::min(1.0f / g, kMax);
			}
		}
	});
	// 薄い縁は、となりと同じ T を入れてある（settle_faint）。先端の速さもそろえる
	const ImageF first = speed;
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = t.index(x, y);
				if (t.pixels[i] == kNever || !(before.pixels[i] < 0.5f)) continue;
				for (int dy = -1; dy <= 1; dy++)
					for (int dx = -1; dx <= 1; dx++) {
						if (!t.inside(x + dx, y + dy)) continue;
						const size_t j = t.index(x + dx, y + dy);
						if (t.pixels[j] == t.pixels[i] && (!part || part->pixels[j] == part->pixels[i])) speed.pixels[i] = std::max(speed.pixels[i], first.pixels[j]);
					}
			}
		}
	});
}

SpeedMotion::SpeedMotion(int width, int height, const std::vector<TurbulenceFrame>& frames, double influence, int threads)
	: width_(width), k_(1.5 * influence / 100.0) {
	// いちばん細かい模様の1/4より粗くならない格子
	to_time_.assign(1, 1.0f);
	if (frames.empty()) return;
	double finest = 1e9;
	for (const auto& f : frames) finest = std::min(finest, f.params.scale / std::exp2(std::clamp(f.params.complexity, 1, 10) - 1));
	step_ = std::clamp(std::floor(finest * 0.25), 1.0, 32.0);
	// 大きい画像で模様が細かいときは、全部の枚数で約200MBに収まる粗さにする
	const double budget = 50e6;
	step_ = std::max(step_, std::sqrt(static_cast<double>(width) * height * static_cast<double>(frames.size()) / budget));
	grid_w_ = static_cast<int>(std::ceil(width / step_)) + 2;
	const int grid_h = static_cast<int>(std::ceil(height / step_)) + 2;
	for (const auto& f : frames) {
		ImageF map;
		turbulence_grid(grid_w_, grid_h, step_, width * 0.5, height * 0.5, f.params, map, threads);
		ratio_ = ratio_ || f.u != 0.0;
		bool replace = false;
		if (grid_time_.add(TrailTime{ f.t, f.u }, replace)) maps_.push_back(std::move(map));
		else if (replace) maps_.back() = std::move(map);
	}
}

bool SpeedMotion::Track::add(const TrailTime& time, bool& replace) {
	// 進行度が戻る所は、いちばん進んだ時刻のまま（時刻の順に並べておく）
	last = std::max(last, time.t + time.u);
	replace = at.size() == 1;
	if (!at.empty() && static_cast<float>(last) <= at.back()) return false;
	at.push_back(static_cast<float>(last));
	return true;
}

void SpeedMotion::Track::find(float time, size_t& a, size_t& b, float& w) const {
	const size_t hi = static_cast<size_t>(std::upper_bound(at.begin(), at.end(), time) - at.begin());
	a = hi == 0 ? 0 : hi - 1;
	b = std::min(hi, at.size() - 1);
	w = b > a ? (time - at[a]) / (at[b] - at[a]) : 0.0f;
}

void SpeedMotion::set_maps(const std::vector<TrailTime>& at, std::vector<Image<uint16_t>> maps) {
	map_time_ = Track{};
	full_maps_.clear();
	for (size_t i = 0; i < at.size(); i++) {
		ratio_ = ratio_ || at[i].u != 0.0;
		bool replace = false;
		if (map_time_.add(at[i], replace)) full_maps_.push_back(std::move(maps[i]));
		else if (replace) full_maps_.back() = std::move(maps[i]);
	}
}

void SpeedMotion::set_influence(const std::vector<InfluenceFrame>& frames) {
	power_time_ = Track{};
	powers_.clear();
	for (const InfluenceFrame& f : frames) {
		ratio_ = ratio_ || f.at.u != 0.0;
		const float k = static_cast<float>(1.5 * f.influence / 100.0);
		bool replace = false;
		if (power_time_.add(f.at, replace)) powers_.push_back(k);
		else if (replace) powers_.back() = k;
	}
}

void SpeedMotion::set_layer(const ImageF& value, const std::vector<PoseFrame>& frames, int height, double scale) {
	layer_time_ = Track{};
	places_.clear();
	// 縮めて置くときは、先に縮めておく（1px ごとに1回しか読まないので）
	double shrink = 1e9;
	for (const PoseFrame& f : frames)
		if (f.place.on) shrink = std::min(shrink, std::sqrt(std::abs(f.place.m[0] * f.place.m[3] - f.place.m[1] * f.place.m[2])) / scale);
	const double r = shrink < 1e9 && shrink > 1.25 ? 1.0 / shrink : 1.0;
	layer_ = r == 1.0 ? value : resize_image(value, scaled_size(value.width, r), scaled_size(value.height, r));
	const double rx = static_cast<double>(layer_.width) / value.width, ry = static_cast<double>(layer_.height) / value.height;
	const double cx = width_ * 0.5 - 0.5, cy = height * 0.5 - 0.5;
	for (const PoseFrame& f : frames) {
		ratio_ = ratio_ || f.at.u != 0.0;
		Placement p = f.place;
		for (int j = 0; j < 4; j++) p.m[j] *= (j < 2 ? rx : ry) / scale;
		p.x = (p.x + value.width * 0.5) * rx - 0.5 - (p.m[0] * cx + p.m[1] * cy);
		p.y = (p.y + value.height * 0.5) * ry - 0.5 - (p.m[2] * cx + p.m[3] * cy);
		bool replace = false;
		if (layer_time_.add(f.at, replace)) places_.push_back(p);
		else if (replace) places_.back() = p;
	}
}

// レイヤーの外は1（影響なし）
float SpeedMotion::layer_value(const Placement& p, int x, int y) const {
	const double qx = p.m[0] * x + p.m[1] * y + p.x, qy = p.m[2] * x + p.m[3] * y + p.y;
	if (!(qx > -1.0 && qy > -1.0 && qx < layer_.width && qy < layer_.height)) return 1.0f;
	const int ix = static_cast<int>(std::floor(qx)), iy = static_cast<int>(std::floor(qy));
	const float fx = static_cast<float>(qx - ix), fy = static_cast<float>(qy - iy);
	auto at = [&](int i, int j) { return layer_.inside(i, j) ? std::clamp(layer_.at(i, j), 0.0f, 1.0f) : 1.0f; };
	const float top = at(ix, iy) + (at(ix + 1, iy) - at(ix, iy)) * fx, bottom = at(ix, iy + 1) + (at(ix + 1, iy + 1) - at(ix, iy + 1)) * fx;
	return top + (bottom - top) * fy;
}

void SpeedMotion::set_full(const std::vector<double>& full, double scale) {
	to_time_.clear();
	for (double f : full) to_time_.push_back(static_cast<float>(1.0 / (std::max(ratio_ ? f : 1.0, 1e-3) * scale)));
	if (to_time_.empty()) to_time_.push_back(static_cast<float>(1.0 / scale));
}

size_t SpeedMotion::bytes() const {
	size_t sum = 0;
	for (const ImageF& m : maps_) sum += m.pixels.size() * sizeof(float);
	sum += layer_.pixels.size() * sizeof(float) + places_.size() * sizeof(Placement);
	for (const auto& m : full_maps_) sum += m.pixels.size() * sizeof(uint16_t);
	return sum;
}

float SpeedMotion::factor(int x, int y, float t) const {
	const size_t i = static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x);
	const size_t p = part_ ? std::min(static_cast<size_t>(part_->pixels[i]), to_time_.size() - 1) : 0;
	const float time = t * to_time_[p];
	size_t a = 0, b = 0;
	float w = 0.0f, m = 1.0f;
	if (!maps_.empty()) {
		grid_time_.find(time, a, b, w);
		const float gx = (static_cast<float>(x) + 0.5f) / static_cast<float>(step_), gy = (static_cast<float>(y) + 0.5f) / static_cast<float>(step_);
		const int ix = static_cast<int>(gx), iy = static_cast<int>(gy);
		const float fx = gx - static_cast<float>(ix), fy = gy - static_cast<float>(iy);
		auto read = [&](const ImageF& map) {
			const float* r0 = &map.pixels[static_cast<size_t>(iy) * static_cast<size_t>(grid_w_) + static_cast<size_t>(ix)];
			const float* r1 = r0 + grid_w_;
			const float top = r0[0] + (r0[1] - r0[0]) * fx, bottom = r1[0] + (r1[1] - r1[0]) * fx;
			return top + (bottom - top) * fy;
		};
		m = read(maps_[a]);
		if (b > a) m += (read(maps_[b]) - m) * w;
	}
	if (!full_maps_.empty()) {
		map_time_.find(time, a, b, w);
		float v = static_cast<float>(full_maps_[a].pixels[i]);
		if (b > a) v += (static_cast<float>(full_maps_[b].pixels[i]) - v) * w;
		m *= v / 65535.0f;
	}
	double k = k_;
	if (!places_.empty()) {
		layer_time_.find(time, a, b, w);
		Placement p = places_[a];
		// 消えている時との間は、つながない
		if (b > a && p.on && places_[b].on) {
			const Placement& q = places_[b];
			for (int j = 0; j < 4; j++) p.m[j] += (q.m[j] - p.m[j]) * w;
			p.x += (q.x - p.x) * w;
			p.y += (q.y - p.y) * w;
		}
		if (p.on) m *= layer_value(p, x, y);
	}
	if (!powers_.empty()) {
		power_time_.find(time, a, b, w);
		k = powers_[a] + (powers_[b] - powers_[a]) * w;
	}
	if (fixed_ && !fixed_->empty()) m *= std::clamp(fixed_->pixels[i], 0.0f, 1.0f);
	return static_cast<float>(std::exp(-k * (1.0 - m)));
}

void motion_speed(const ImageF& base, const SpeedMotion& motion, const ImageF& t, ImageF& out, int threads) {
	out = base;
	parallel_for(base.height, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < base.width; x++) {
				const size_t i = base.index(x, y);
				if (base.pixels[i] > 0.0f) out.pixels[i] = base.pixels[i] * motion.factor(x, y, t.pixels[i] == kNever ? 0.0f : t.pixels[i]);
			}
		}
	});
}

} // namespace af2
