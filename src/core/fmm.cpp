#include "core/fmm.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace af2 {

namespace {

enum : uint8_t { kFar = 0, kTrial = 1, kKnown = 2, kBorder = 3 };

// 位置つきの4分ヒープ（候補の T を下げるときに入れ直さない。S8で速くした）
class Heap {
public:
	explicit Heap(size_t n) : pos_(n, -1) {}
	bool empty() const { return items_.empty(); }
	// 入っていなければ足す。入っていて今より小さければ下げる
	void push_or_decrease(int index, float t) {
		int p = pos_[static_cast<size_t>(index)];
		if (p < 0) {
			p = static_cast<int>(items_.size());
			items_.push_back(Item{ t, index });
		} else {
			if (!(t < items_[static_cast<size_t>(p)].t)) return;
			items_[static_cast<size_t>(p)].t = t;
		}
		up(p);
	}
	int pop() {
		const int top = items_[0].index;
		pos_[static_cast<size_t>(top)] = -1;
		const Item last = items_.back();
		items_.pop_back();
		if (!items_.empty()) {
			items_[0] = last;
			pos_[static_cast<size_t>(last.index)] = 0;
			down(0);
		}
		return top;
	}

private:
	struct Item {
		float t;
		int index;
	};
	// 同じ T なら番号の小さい方を先にする（並べ方で結果が変わらないように）
	static bool less(const Item& a, const Item& b) { return a.t < b.t || (a.t == b.t && a.index < b.index); }
	void set(int p, const Item& it) {
		items_[static_cast<size_t>(p)] = it;
		pos_[static_cast<size_t>(it.index)] = p;
	}
	void up(int p) {
		const Item it = items_[static_cast<size_t>(p)];
		while (p > 0) {
			const int parent = (p - 1) >> 2;
			if (!less(it, items_[static_cast<size_t>(parent)])) break;
			set(p, items_[static_cast<size_t>(parent)]);
			p = parent;
		}
		set(p, it);
	}
	void down(int p) {
		const int n = static_cast<int>(items_.size());
		const Item it = items_[static_cast<size_t>(p)];
		for (;;) {
			const int c0 = p * 4 + 1;
			if (c0 >= n) break;
			int best = c0;
			const int c1 = std::min(c0 + 4, n);
			for (int c = c0 + 1; c < c1; c++)
				if (less(items_[static_cast<size_t>(c)], items_[static_cast<size_t>(best)])) best = c;
			if (!less(items_[static_cast<size_t>(best)], it)) break;
			set(p, items_[static_cast<size_t>(best)]);
			p = best;
		}
		set(p, it);
	}
	std::vector<Item> items_;
	std::vector<int> pos_;
};

// 1つの軸の上流側の値。second が使えるときは2次精度にする
struct Axis {
	bool valid = false;
	double alpha = 1.0;	 // 係数（1次=1、2次=9/4）
	double beta = 0.0;	 // 上流の値（2次は (4T1 - T2)/3）
	double first = 0.0;	 // 1次のときの上流の値（2次で解けないときに戻す）
};

// 外側に2pxの枠をつけた格子で解く（端の判定を減らして速くする。S8）
class Marcher {
public:
	static constexpr int kPad = 2;
	Marcher(const ImageF& speed, ImageF& out) : w_(speed.width), h_(speed.height), W_(speed.width + 2 * kPad), out_(out) {
		const size_t N = static_cast<size_t>(W_) * static_cast<size_t>(h_ + 2 * kPad);
		F_.assign(N, 0.0f);
		T_.assign(N, kNever);
		state_.assign(N, kBorder);
		for (int y = 0; y < h_; y++) {
			const size_t p = at(0, y);
			std::copy_n(&speed.pixels[static_cast<size_t>(y) * static_cast<size_t>(w_)], static_cast<size_t>(w_), &F_[p]);
			std::fill_n(&state_[p], static_cast<size_t>(w_), kFar);
		}
		heap_ = Heap(N);
	}
	size_t at(int x, int y) const { return static_cast<size_t>(y + kPad) * static_cast<size_t>(W_) + static_cast<size_t>(x + kPad); }

	void candidate(size_t p, float t) {
		if (state_[p] == kKnown || !(t < T_[p])) return;
		T_[p] = t;
		state_[p] = kTrial;
		heap_.push_or_decrease(static_cast<int>(p), t);
	}
	void freeze(size_t p, float t) {
		T_[p] = t;
		state_[p] = kKnown;
	}
	bool known(size_t p) const { return state_[p] == kKnown; }
	bool open(size_t p) const { return state_[p] == kFar || state_[p] == kTrial; }
	// 確定した所の隣を候補にする
	void push_neighbors(size_t p) {
		const size_t nb[4] = { p + 1, p - 1, p + static_cast<size_t>(W_), p - static_cast<size_t>(W_) };
		for (size_t q : nb) {
			if (!open(q)) continue;
			const double t = solve(q);
			if (t < T_[q]) {
				T_[q] = static_cast<float>(t);
				state_[q] = kTrial;
				heap_.push_or_decrease(static_cast<int>(q), T_[q]);
			}
		}
	}
	void run() {
		while (!heap_.empty()) {
			const size_t p = static_cast<size_t>(heap_.pop());
			state_[p] = kKnown;
			push_neighbors(p);
		}
		for (int y = 0; y < h_; y++)
			std::copy_n(&T_[at(0, y)], static_cast<size_t>(w_), &out_.pixels[static_cast<size_t>(y) * static_cast<size_t>(w_)]);
	}

private:
	Axis axis(size_t p, size_t step) const {
		Axis a;
		double best = kNever;
		double best2 = kNever;
		const size_t p1[2] = { p - step, p + step };
		const size_t p2[2] = { p - 2 * step, p + 2 * step };
		for (int k = 0; k < 2; k++) {
			if (state_[p1[k]] != kKnown) continue;
			const double t1 = T_[p1[k]];
			if (t1 >= best) continue;
			best = t1;
			best2 = kNever;
			if (state_[p2[k]] == kKnown && T_[p2[k]] <= t1) best2 = T_[p2[k]];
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
	}

	double solve(size_t p) const {
		const double f = F_[p];
		if (!(f > 0.0)) return kNever;
		const Axis ax = axis(p, 1);
		const Axis ay = axis(p, static_cast<size_t>(W_));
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
	}

	int w_, h_, W_;
	ImageF& out_;
	std::vector<float> F_, T_;
	std::vector<uint8_t> state_;
	Heap heap_{ 0 };
};

FmmStats stats_of(const ImageF& out) {
	FmmStats stats;
	for (float v : out.pixels) {
		if (v != kNever) {
			stats.known++;
			stats.t_max = std::max(stats.t_max, v);
		}
	}
	return stats;
}

} // namespace

FmmStats fast_marching(const ImageF& speed, const std::vector<Source>& sources, ImageF& out, const ImageF* initial) {
	const int w = speed.width;
	const int h = speed.height;
	out = ImageF(w, h, kNever);
	if (w <= 0 || h <= 0) return FmmStats{};
	Marcher m(speed, out);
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
				const float f = F[out.index(x, y)];
				if (!(f > 0.0f)) continue;
				m.candidate(m.at(x, y), static_cast<float>(s.t0 + std::max(0.0, d - s.radius) / f));
			}
		}
	}
	// ピクセルごとの始点は「候補」として入れる（隣から早く届けば、そちらが勝つ）
	if (initial && initial->width == w && initial->height == h) {
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = out.index(x, y);
				const float t0 = initial->pixels[i];
				if (t0 == kNever || !(F[i] > 0.0f)) continue;
				m.candidate(m.at(x, y), t0);
			}
		}
	}
	m.run();
	return stats_of(out);
}

FmmStats fast_marching_from(const ImageF& speed, const ImageF& known, ImageF& out) {
	const int w = speed.width;
	const int h = speed.height;
	out = ImageF(w, h, kNever);
	if (w <= 0 || h <= 0 || known.width != w || known.height != h) return FmmStats{};
	Marcher m(speed, out);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			if (known.pixels[known.index(x, y)] != kNever) m.freeze(m.at(x, y), known.pixels[known.index(x, y)]);
	// 確定した所のうち、確定していない隣がある所だけから広げる
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const size_t p = m.at(x, y);
			if (!m.known(p)) continue;
			if (m.open(p - 1) || m.open(p + 1) || m.open(p - static_cast<size_t>(w + 2 * Marcher::kPad)) ||
				m.open(p + static_cast<size_t>(w + 2 * Marcher::kPad)))
				m.push_neighbors(p);
		}
	}
	m.run();
	return stats_of(out);
}

} // namespace af2
