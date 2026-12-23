#include "core/trail.h"

#include <algorithm>
#include <cmath>

#include "core/arrival.h"
#include "core/parallel.h"

namespace af2 {

Trail connect_trail(const Trail& frames, size_t max_points) {
	Trail out;
	if (frames.empty()) return out;
	auto step_of = [](const TrailPoint& a, const TrailPoint& b) { return std::max(1.0, std::min(a.radius, b.radius) * 0.25); };
	auto move_of = [](const TrailPoint& a, const TrailPoint& b) { return std::max(std::hypot(b.x - a.x, b.y - a.y), std::abs(b.radius - a.radius)); };
	double need = 0.0;
	for (size_t i = 1; i < frames.size(); i++) need += move_of(frames[i - 1], frames[i]) / step_of(frames[i - 1], frames[i]);
	const double wide = std::max(1.0, need / std::max<double>(static_cast<double>(max_points), 1.0));
	out.push_back(frames[0]);
	for (size_t i = 1; i < frames.size(); i++) {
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
			for (const TrailPoint& q : trail) {
				Source s{ q.x + ox, q.y + oy, q.radius, q.t + q.u * f, part ? static_cast<int>(p) : -1 };
				const double r = std::max(s.radius, 0.0) + 1.0;
				if (s.x + r < 0.0 || s.y + r < 0.0 || s.x - r > mask.width || s.y - r > mask.height) continue;
				if (part && (s.x + r < parts[p].x0 || s.y + r < parts[p].y0 || s.x - r > parts[p].x1 || s.y - r > parts[p].y1)) continue;
				hit = hit || touches(mask, s, part);
				out.push_back(s);
			}
			if (hit) continue;
			Source s{ trail[0].x, trail[0].y, trail[0].radius, 0.0, -1 };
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

SpeedMotion::SpeedMotion(int width, int height, const std::vector<TurbulenceFrame>& frames, double influence, int threads)
	: width_(width), k_(1.5 * influence / 100.0) {
	// いちばん細かい模様の1/4より粗くならない格子
	double finest = 1e9;
	for (const auto& f : frames) finest = std::min(finest, f.params.scale / std::exp2(std::clamp(f.params.complexity, 1, 10) - 1));
	step_ = std::clamp(std::floor(finest * 0.25), 1.0, 32.0);
	// 大きい画像で模様が細かいときは、全部の枚数で約200MBに収まる粗さにする
	const double budget = 50e6;
	step_ = std::max(step_, std::sqrt(static_cast<double>(width) * height * static_cast<double>(frames.size()) / budget));
	grid_w_ = static_cast<int>(std::ceil(width / step_)) + 2;
	const int grid_h = static_cast<int>(std::ceil(height / step_)) + 2;
	double last = 0.0;
	for (const auto& f : frames) {
		ratio_ = ratio_ || f.u != 0.0;
		// 進行度が戻る所は、いちばん進んだ時刻のまま（時刻の順に並べておく）
		last = std::max(last, f.t + f.u);
		ImageF map;
		turbulence_grid(grid_w_, grid_h, step_, width * 0.5, height * 0.5, f.params, map, threads);
		if (!at_.empty() && static_cast<float>(last) <= at_.back()) {
			if (maps_.size() == 1) maps_.back() = std::move(map);  // 始まる前に動いた分
			continue;
		}
		at_.push_back(static_cast<float>(last));
		maps_.push_back(std::move(map));
	}
	to_time_.assign(1, 1.0f);
}

void SpeedMotion::set_full(const std::vector<double>& full, double scale) {
	to_time_.clear();
	for (double f : full) to_time_.push_back(static_cast<float>(1.0 / (std::max(ratio_ ? f : 1.0, 1e-3) * scale)));
	if (to_time_.empty()) to_time_.push_back(static_cast<float>(1.0 / scale));
}

size_t SpeedMotion::bytes() const {
	size_t sum = 0;
	for (const ImageF& m : maps_) sum += m.pixels.size() * sizeof(float);
	return sum;
}

float SpeedMotion::factor(int x, int y, float t) const {
	const size_t i = static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x);
	const size_t p = part_ ? std::min(static_cast<size_t>(part_->pixels[i]), to_time_.size() - 1) : 0;
	const float time = t * to_time_[p];
	// 時刻をはさむ2枚
	const size_t hi = static_cast<size_t>(std::upper_bound(at_.begin(), at_.end(), time) - at_.begin());
	const size_t a = hi == 0 ? 0 : hi - 1, b = std::min(hi, at_.size() - 1);
	const float w = b > a ? (time - at_[a]) / (at_[b] - at_[a]) : 0.0f;
	const float gx = (static_cast<float>(x) + 0.5f) / static_cast<float>(step_), gy = (static_cast<float>(y) + 0.5f) / static_cast<float>(step_);
	const int ix = static_cast<int>(gx), iy = static_cast<int>(gy);
	const float fx = gx - static_cast<float>(ix), fy = gy - static_cast<float>(iy);
	auto read = [&](const ImageF& m) {
		const float* r0 = &m.pixels[static_cast<size_t>(iy) * static_cast<size_t>(grid_w_) + static_cast<size_t>(ix)];
		const float* r1 = r0 + grid_w_;
		const float top = r0[0] + (r0[1] - r0[0]) * fx, bottom = r1[0] + (r1[1] - r1[0]) * fx;
		return top + (bottom - top) * fy;
	};
	float m = read(maps_[a]);
	if (b > a) m += (read(maps_[b]) - m) * w;
	if (fixed_ && !fixed_->empty()) m *= std::clamp(fixed_->pixels[i], 0.0f, 1.0f);
	return static_cast<float>(std::exp(-k_ * (1.0 - m)));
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
