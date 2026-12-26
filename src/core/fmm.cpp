#include "core/fmm.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <utility>

#include "core/trail.h"

namespace af2 {

namespace {

// 候補の待ち行列。小さい T から取り出す。同じ T なら番号の小さい方を先にする（並べ方で結果が変わらないように）
// T を幅 width_ の箱に分けて入れ、今の箱だけを並べ替える。1つの大きいヒープより、メモリの遠い所を触らないので速い。
// T が下がったときは入れ直し、古い方は取り出したときに捨てる（使う側が今の T と比べる）
class FrontQueue {
public:
	FrontQueue() : boxes_(kBoxes) {}

	void push(float t, int index) {
		const uint64_t key = make_key(t, index);
		// 窓の外と、窓を作る前（始点）は far_ に置き、窓を動かすときに入れ直す
		const double b = (static_cast<double>(t) - origin_) * inv_width_;
		if (box_ >= kBoxes || !(b < kBoxes)) {
			far_.push_back(key);
			return;
		}
		const int box = b > 0.0 ? static_cast<int>(b) : 0;
		if (box <= box_) {
			// 今の箱に入る物（並べ替えたあとに来た物）は、小さいヒープで持つ
			late_.push_back(key);
			std::push_heap(late_.begin(), late_.end(), std::greater<uint64_t>());
		} else {
			boxes_[static_cast<size_t>(box)].push_back(key);
		}
	}
	bool pop(float& t, int& index) {
		while (now_.empty() && late_.empty())
			if (!next_box()) return false;
		uint64_t key;
		if (late_.empty() || (!now_.empty() && now_.back() < late_.front())) {
			key = now_.back();
			now_.pop_back();
		} else {
			std::pop_heap(late_.begin(), late_.end(), std::greater<uint64_t>());
			key = late_.back();
			late_.pop_back();
		}
		index = static_cast<int>(static_cast<uint32_t>(key));
		t = key_t(key);
		return true;
	}

private:
	static constexpr int kBoxes = 2048;
	static constexpr double kWidth = 1.0 / 64.0;	// 箱の幅の最小（T は px。1つの箱が数十個になり、並べ替えが軽い）

	// 上32bit = 大小の順がそのまま比べられる形の T、下32bit = 番号
	static uint64_t make_key(float t, int index) {
		uint32_t bits;
		t += 0.0f;	// −0 を 0 にする
		std::memcpy(&bits, &t, sizeof(bits));
		bits = (bits & 0x80000000u) ? ~bits : (bits | 0x80000000u);
		return (static_cast<uint64_t>(bits) << 32) | static_cast<uint32_t>(index);
	}
	static float key_t(uint64_t key) {
		uint32_t bits = static_cast<uint32_t>(key >> 32);
		bits = (bits & 0x80000000u) ? (bits & 0x7fffffffu) : ~bits;
		float t;
		std::memcpy(&t, &bits, sizeof(t));
		return t;
	}
	// 次の、中身のある箱へ進む。無ければ false
	bool next_box() {
		for (;;) {
			while (++box_ < kBoxes) {
				auto& b = boxes_[static_cast<size_t>(box_)];
				if (b.empty()) continue;
				now_.swap(b);
				b.clear();
				std::sort(now_.begin(), now_.end(), std::greater<uint64_t>());
				return true;
			}
			if (far_.empty()) return false;
			move_window();
		}
	}
	// 窓を far_ の最小から始め直す。箱の幅は、far_ の半分くらいが窓に入るように決める
	// （遅い所が多いと T がとても大きく散らばる。幅が決まっていると、窓を何度も動かすことになる）
	void move_window() {
		uint64_t low = far_.front();
		for (uint64_t k : far_) low = std::min(low, k);
		std::vector<uint64_t> sample;
		const size_t step = far_.size() / 1024 + 1;
		for (size_t i = 0; i < far_.size(); i += step) sample.push_back(far_[i]);
		std::nth_element(sample.begin(), sample.begin() + static_cast<std::ptrdiff_t>(sample.size() / 2), sample.end());
		const double t0 = key_t(low), t_half = key_t(sample[sample.size() / 2]);
		origin_ = t0;
		inv_width_ = 1.0 / std::max(kWidth, (t_half - t0) / (kBoxes / 2));
		box_ = -1;
		std::vector<uint64_t> rest;
		for (uint64_t k : far_) {
			const double b = (static_cast<double>(key_t(k)) - origin_) * inv_width_;
			if (b < kBoxes) boxes_[static_cast<size_t>(b)].push_back(k);
			else rest.push_back(k);
		}
		far_.swap(rest);
	}

	std::vector<std::vector<uint64_t>> boxes_;
	std::vector<uint64_t> now_;	 // 今の箱（大きい順。後ろから取り出す）
	std::vector<uint64_t> late_;  // 今の箱に後から来た物（最小ヒープ）
	std::vector<uint64_t> far_;	 // 窓の外
	double origin_ = 0.0, inv_width_ = 1.0;
	int box_ = kBoxes;	// 今の箱の番号。最初は窓が無いので、全部 far_ に入れる
};

// 1つの軸の上流側の値。second が使えるときは2次精度にする
struct Axis {
	bool valid = false;
	double alpha = 1.0;	 // 係数（1次=1、2次=9/4）
	double beta = 0.0;	 // 上流の値（2次は (4T1 - T2)/3）
	double first = 0.0;	 // 1次のときの上流の値（2次で解けないときに戻す）
};

// 外側に2pxの枠をつけた格子で解く（端の判定を減らして速くする。S8）
// Fenced：番号の違うピクセルの間は通れない（S16）。使わないときに遅くならないように、型で分ける
template <bool Fenced>
class Marcher {
public:
	static constexpr int kPad = 2;
	Marcher(const ImageF& speed, ImageF& out, const SpeedMotion* motion, const Image<int32_t>* fence)
		: w_(speed.width), h_(speed.height), W_(speed.width + 2 * kPad), out_(out), motion_(motion) {
		const size_t N = static_cast<size_t>(W_) * static_cast<size_t>(h_ + 2 * kPad);
		known_.assign(N, kNever);
		cells_.assign(N, Cell{ kNever, 0.0f });
		for (int y = 0; y < h_; y++) {
			const float* f = &speed.pixels[static_cast<size_t>(y) * static_cast<size_t>(w_)];
			Cell* c = &cells_[at(0, y)];
			for (int x = 0; x < w_; x++) c[x].f = f[x] > 0.0f ? f[x] : 0.0f;
		}
		if constexpr (Fenced) {
			group_.assign(N, -1);
			for (int y = 0; y < h_; y++) std::copy_n(&fence->pixels[static_cast<size_t>(y) * static_cast<size_t>(w_)], static_cast<size_t>(w_), &group_[at(0, y)]);
		}
	}
	// 2つのピクセルの間を通れるか
	bool joined(size_t a, size_t b) const {
		if constexpr (Fenced) return group_[a] == group_[b];
		else return (void)a, (void)b, true;
	}
	size_t at(int x, int y) const { return static_cast<size_t>(y + kPad) * static_cast<size_t>(W_) + static_cast<size_t>(x + kPad); }

	void candidate(size_t p, float t) {
		if (known(p) || !(t < cells_[p].t)) return;
		cells_[p].t = t;
		queue_.push(t, static_cast<int>(p));
	}
	void freeze(size_t p, float t) { known_[p] = t; }
	bool known(size_t p) const { return known_[p] != kNever; }
	// まだ確定していなくて、広がれる所
	bool open(size_t p) const { return known_[p] == kNever && cells_[p].f > 0.0f; }
	// 確定した所の隣を候補にする
	void push_neighbors(size_t p) {
		const size_t nb[4] = { p + 1, p - 1, p + static_cast<size_t>(W_), p - static_cast<size_t>(W_) };
		for (size_t q : nb) {
			if (!open(q) || !joined(p, q)) continue;
			const double t = solve(q);
			if (t < cells_[q].t) {
				cells_[q].t = static_cast<float>(t);
				queue_.push(cells_[q].t, static_cast<int>(q));
			}
		}
	}
	void run() {
		float t;
		int index;
		while (queue_.pop(t, index)) {
			const size_t p = static_cast<size_t>(index);
			// 下がる前の古い候補と、もう確定した所は捨てる
			if (known(p) || t != cells_[p].t) continue;
			known_[p] = cells_[p].t;
			push_neighbors(p);
		}
		for (int y = 0; y < h_; y++)
			std::copy_n(&known_[at(0, y)], static_cast<size_t>(w_), &out_.pixels[static_cast<size_t>(y) * static_cast<size_t>(w_)]);
	}

private:
	struct Cell {
		float t;  // 候補の T
		float f;  // 速さ（0 = 通れない。枠も0）
	};
	Axis axis(size_t p, size_t step) const {
		Axis a;
		// 確定していない所は kNever なので、小さい方が上流
		const float m = joined(p, p - step) ? known_[p - step] : kNever, n = joined(p, p + step) ? known_[p + step] : kNever;
		const bool back = m <= n;
		const float t1 = back ? m : n;
		if (t1 == kNever) return a;
		const size_t next = back ? p - 2 * step : p + 2 * step;
		const float t2 = joined(p, next) ? known_[next] : kNever;
		a.valid = true;
		a.first = t1;
		if (t2 <= t1) {
			a.alpha = 9.0 / 4.0;
			a.beta = (4.0 * a.first - t2) / 3.0;
		} else {
			a.alpha = 1.0;
			a.beta = a.first;
		}
		return a;
	}

	double solve(size_t p) const {
		const Axis ax = axis(p, 1);
		const Axis ay = axis(p, static_cast<size_t>(W_));
		double f = cells_[p].f;
		if (motion_) {
			// 動く速度マップ：先端がここへ来る時（確定した隣の T）の値を使う
			const double from = std::min(ax.valid ? ax.first : kNever, ay.valid ? ay.first : kNever);
			f *= motion_->factor(static_cast<int>(p % static_cast<size_t>(W_)) - kPad, static_cast<int>(p / static_cast<size_t>(W_)) - kPad, static_cast<float>(from));
		}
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
	std::vector<float> known_;	// 確定した T（まだの所は kNever）
	std::vector<Cell> cells_;
	FrontQueue queue_;
	const SpeedMotion* motion_;
	std::vector<int32_t> group_;  // かたまりの番号（枠は −1）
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

template <bool Fenced>
FmmStats march(const ImageF& speed, const std::vector<Source>& sources, ImageF& out, const ImageF* initial, const Image<int32_t>* part,
			   const SpeedMotion* motion) {
	const int w = speed.width;
	const int h = speed.height;
	out = ImageF(w, h, kNever);
	if (w <= 0 || h <= 0) return FmmStats{};
	Marcher<Fenced> m(speed, out, motion, part);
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
				if (part && s.part >= 0 && part->pixels[out.index(x, y)] != s.part) continue;
				const float f = F[out.index(x, y)];
				if (!(f > 0.0f)) continue;
				double t = s.t0 + std::max(0.0, d - s.radius) / f;
				if (s.swept && d <= s.radius) {
					// 前の円の縁から今の円の縁までの、どこにいるか
					const double before = std::hypot(x + 0.5 - s.px, y + 0.5 - s.py) - s.pr;
					if (before <= 0.0) continue;  // 前の円の中（もう置いてある）
					t = s.pt + (s.t0 - s.pt) * before / (before + (s.radius - d));
				}
				m.candidate(m.at(x, y), static_cast<float>(t));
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

template <bool Fenced>
FmmStats march_from(const ImageF& speed, const ImageF& known, ImageF& out, const SpeedMotion* motion, const Image<int32_t>* fence) {
	const int w = speed.width;
	const int h = speed.height;
	out = ImageF(w, h, kNever);
	if (w <= 0 || h <= 0 || known.width != w || known.height != h) return FmmStats{};
	Marcher<Fenced> m(speed, out, motion, fence);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			if (known.pixels[known.index(x, y)] != kNever) m.freeze(m.at(x, y), known.pixels[known.index(x, y)]);
	// 確定した所のうち、確定していない隣がある所だけから広げる
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const size_t p = m.at(x, y);
			if (!m.known(p)) continue;
			if (m.open(p - 1) || m.open(p + 1) || m.open(p - static_cast<size_t>(w + 2 * Marcher<Fenced>::kPad)) ||
				m.open(p + static_cast<size_t>(w + 2 * Marcher<Fenced>::kPad)))
				m.push_neighbors(p);
		}
	}
	m.run();
	return stats_of(out);
}

} // namespace

FmmStats fast_marching(const ImageF& speed, const std::vector<Source>& sources, ImageF& out, const ImageF* initial, const Image<int32_t>* part,
					   const SpeedMotion* motion, bool fence) {
	return part && fence ? march<true>(speed, sources, out, initial, part, motion) : march<false>(speed, sources, out, initial, part, motion);
}

FmmStats fast_marching_from(const ImageF& speed, const ImageF& known, ImageF& out, const SpeedMotion* motion, const Image<int32_t>* fence) {
	return fence ? march_from<true>(speed, known, out, motion, fence) : march_from<false>(speed, known, out, motion, nullptr);
}

} // namespace af2
