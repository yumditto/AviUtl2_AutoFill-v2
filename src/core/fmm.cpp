#include "core/fmm.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>

namespace af2 {

namespace {

enum : uint8_t { kFar = 0, kTrial = 1, kKnown = 2 };

struct Entry {
	float t;
	int index;
	bool operator>(const Entry& o) const { return t > o.t; }
};

// 1つの軸の上流側の値。second が使えるときは2次精度にする
struct Axis {
	bool valid = false;
	double alpha = 1.0;	 // 係数（1次=1、2次=9/4）
	double beta = 0.0;	 // 上流の値（2次は (4T1 - T2)/3）
	double first = 0.0;	 // 1次のときの上流の値（2次で解けないときに戻す）
};

} // namespace

FmmStats fast_marching(const ImageF& speed, const std::vector<Source>& sources, ImageF& out, const ImageF* initial) {
	const int w = speed.width;
	const int h = speed.height;
	out = ImageF(w, h, kNever);
	FmmStats stats;
	if (w <= 0 || h <= 0) return stats;

	const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
	std::vector<uint8_t> state(n, kFar);
	std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> heap;
	auto& T = out.pixels;
	const auto& F = speed.pixels;

	// 始点：半径＋1px の中は、中心からの距離で直接決めて候補にする。
	// 確定にはしない（遅延の大きい点に、ほかの点から先に届いたら、早い方を使う）
	for (const auto& s : sources) {
		const double reach = std::max(s.radius, 0.0) + 1.0;
		const int x0 = std::max(0, static_cast<int>(std::floor(s.x - reach)));
		const int x1 = std::min(w - 1, static_cast<int>(std::ceil(s.x + reach)));
		const int y0 = std::max(0, static_cast<int>(std::floor(s.y - reach)));
		const int y1 = std::min(h - 1, static_cast<int>(std::ceil(s.y + reach)));
		for (int y = y0; y <= y1; y++) {
			for (int x = x0; x <= x1; x++) {
				const double d = std::hypot(x + 0.5 - s.x, y + 0.5 - s.y);
				if (d > reach) continue;
				const size_t i = out.index(x, y);
				const float f = F[i];
				if (!(f > 0.0f)) continue;
				const double t = s.t0 + std::max(0.0, d - s.radius) / f;
				if (t < T[i]) {
					T[i] = static_cast<float>(t);
					state[i] = kTrial;
					heap.push(Entry{ T[i], static_cast<int>(i) });
				}
			}
		}
	}
	// ピクセルごとの始点は「候補」として入れる（隣から早く届けば、そちらが勝つ）
	if (initial && initial->width == w && initial->height == h) {
		for (size_t i = 0; i < n; i++) {
			const float t0 = initial->pixels[i];
			if (t0 == kNever || !(F[i] > 0.0f) || !(t0 < T[i])) continue;
			T[i] = t0;
			state[i] = kTrial;
			heap.push(Entry{ t0, static_cast<int>(i) });
		}
	}
	auto solve = [&](int x, int y) -> double {
		const size_t i = out.index(x, y);
		const double f = F[i];
		if (!(f > 0.0)) return kNever;
		auto axis = [&](int dx, int dy) {
			Axis a;
			double best = kNever;
			double best2 = kNever;
			for (int sgn = -1; sgn <= 1; sgn += 2) {
				const int x1 = x + dx * sgn, y1 = y + dy * sgn;
				if (!out.inside(x1, y1)) continue;
				const size_t j = out.index(x1, y1);
				if (state[j] != kKnown) continue;
				const double t1 = T[j];
				if (t1 >= best) continue;
				best = t1;
				best2 = kNever;
				const int x2 = x + 2 * dx * sgn, y2 = y + 2 * dy * sgn;
				if (out.inside(x2, y2)) {
					const size_t k = out.index(x2, y2);
					if (state[k] == kKnown && T[k] <= t1) best2 = T[k];
				}
			}
			if (best == kNever) return a;
			a.valid = true;
			a.first = best;
			if (best2 != kNever) {
				a.alpha = 9.0 / 4.0;
				a.beta = (4.0 * best - best2) / 3.0;
			} else {
				a.alpha = 1.0;
				a.beta = best;
			}
			return a;
		};
		Axis ax = axis(1, 0);
		Axis ay = axis(0, 1);
		const double rhs = 1.0 / (f * f);
		// Σ alpha (t - beta)^2 = rhs を解く。上流条件（t ≧ beta）を満たさなければ軸を減らす
		auto two = [&](const Axis& a, const Axis& b, double& t) {
			const double A = a.alpha + b.alpha;
			const double B = -2.0 * (a.alpha * a.beta + b.alpha * b.beta);
			const double C = a.alpha * a.beta * a.beta + b.alpha * b.beta * b.beta - rhs;
			const double disc = B * B - 4.0 * A * C;
			if (disc < 0.0) return false;
			t = (-B + std::sqrt(disc)) / (2.0 * A);
			return t >= a.beta && t >= b.beta;
		};
		auto one = [&](const Axis& a) { return a.beta + std::sqrt(rhs / a.alpha); };
		auto first_order = [](Axis a) {
			a.alpha = 1.0;
			a.beta = a.first;
			return a;
		};
		double t = kNever;
		if (ax.valid && ay.valid) {
			if (two(ax, ay, t)) return t;
			if (two(first_order(ax), first_order(ay), t)) return t;
			return std::min(one(first_order(ax)), one(first_order(ay)));
		}
		if (ax.valid) return one(ax);
		if (ay.valid) return one(ay);
		return kNever;
	};
	auto push_neighbors = [&](int x, int y) {
		static const int dx[4] = { 1, -1, 0, 0 };
		static const int dy[4] = { 0, 0, 1, -1 };
		for (int k = 0; k < 4; k++) {
			const int nx = x + dx[k], ny = y + dy[k];
			if (!out.inside(nx, ny)) continue;
			const size_t j = out.index(nx, ny);
			if (state[j] == kKnown) continue;
			const double t = solve(nx, ny);
			if (t < T[j]) {
				T[j] = static_cast<float>(t);
				state[j] = kTrial;
				heap.push(Entry{ T[j], static_cast<int>(j) });
			}
		}
	};
	while (!heap.empty()) {
		const Entry e = heap.top();
		heap.pop();
		const size_t i = static_cast<size_t>(e.index);
		if (state[i] == kKnown || e.t != T[i]) continue;  // 古い候補
		state[i] = kKnown;
		push_neighbors(static_cast<int>(i % static_cast<size_t>(w)), static_cast<int>(i / static_cast<size_t>(w)));
	}

	for (size_t i = 0; i < n; i++) {
		if (T[i] != kNever) {
			stats.known++;
			stats.t_max = std::max(stats.t_max, T[i]);
		}
	}
	return stats;
}

} // namespace af2
