#include "core/color_parts.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <numeric>
#include <utility>

#include "core/distance.h"
#include "core/parallel.h"

namespace af2 {

namespace {

// 2つの色の差：いちばん違う成分の差（0〜255）
int color_gap(uint32_t a, uint32_t b) {
	const int r = std::abs(static_cast<int>(a >> 16 & 255) - static_cast<int>(b >> 16 & 255));
	const int g = std::abs(static_cast<int>(a >> 8 & 255) - static_cast<int>(b >> 8 & 255));
	const int c = std::abs(static_cast<int>(a & 255) - static_cast<int>(b & 255));
	return std::max({ r, g, c });
}

// つながりをまとめる木。番号の小さい方を根にする（並べ方で結果が変わらないように）
class Joined {
public:
	explicit Joined(size_t n) : up_(n) { std::iota(up_.begin(), up_.end(), 0); }
	int32_t root(int32_t i) {
		while (up_[static_cast<size_t>(i)] != i) {
			int32_t& p = up_[static_cast<size_t>(i)];
			p = up_[static_cast<size_t>(p)];
			i = p;
		}
		return i;
	}
	void join(int32_t a, int32_t b) {
		a = root(a);
		b = root(b);
		if (a != b) up_[static_cast<size_t>(std::max(a, b))] = std::min(a, b);
	}

private:
	std::vector<int32_t> up_;
};

// 上下左右の、画像の中のピクセルに f を呼ぶ
template <typename F>
void around(size_t i, int w, int h, F&& f) {
	const size_t W = static_cast<size_t>(w);
	const size_t x = i % W, y = i / W;
	if (x > 0) f(i - 1);
	if (x + 1 < W) f(i + 1);
	if (y > 0) f(i - W);
	if (y + 1 < static_cast<size_t>(h)) f(i + W);
}

// 出力の大きさの画像 from から、計算解像度のピクセル (x, y) の真ん中にあるピクセルの番号
class Nearest {
public:
	Nearest(int w, int h, int from_w, int from_h) : x_(static_cast<size_t>(w)), y_(static_cast<size_t>(h)) {
		for (int x = 0; x < w; x++) x_[static_cast<size_t>(x)] = std::min(static_cast<size_t>((x + 0.5) * from_w / w), static_cast<size_t>(from_w - 1));
		for (int y = 0; y < h; y++)
			y_[static_cast<size_t>(y)] = std::min(static_cast<size_t>((y + 0.5) * from_h / h), static_cast<size_t>(from_h - 1)) * static_cast<size_t>(from_w);
	}
	size_t at(int x, int y) const { return y_[static_cast<size_t>(y)] + x_[static_cast<size_t>(x)]; }

private:
	std::vector<size_t> x_, y_;
};

} // namespace

int color_regions(const Image<uint32_t>& color, const ImageF& alpha, double diff, Image<int32_t>& label, int threads) {
	const int w = alpha.width, h = alpha.height;
	const size_t n = alpha.pixels.size(), W = static_cast<size_t>(w);
	label = Image<int32_t>(w, h, -1);
	if (n == 0 || color.pixels.size() != n) return 0;
	const int limit = std::clamp(static_cast<int>(std::lround(diff * 255.0)), 1, 255);
	const auto& c = color.pixels;
	auto solid = [&](size_t i) { return alpha.pixels[i] >= 0.5f; };
	auto same = [&](size_t a, size_t b) { return color_gap(c[a], c[b]) < limit; };
	// 1. 中身
	std::vector<uint8_t> core(n, 0);
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = alpha.index(x, y);
				if (!solid(i)) continue;
				bool flat = true;
				for (int oy = -1; oy <= 1 && flat; oy++) {
					for (int ox = -1; ox <= 1 && flat; ox++) {
						if (!alpha.inside(x + ox, y + oy)) continue;
						const size_t j = alpha.index(x + ox, y + oy);
						flat = !solid(j) || same(i, j);
					}
				}
				core[i] = flat ? 1 : 0;
			}
		}
	});
	Joined tree(n);
	for (size_t i = 0; i < n; i++) {
		if (!core[i]) continue;
		if (i % W > 0 && core[i - 1] && same(i, i - 1)) tree.join(static_cast<int32_t>(i), static_cast<int32_t>(i - 1));
		if (i >= W && core[i - W] && same(i, i - W)) tree.join(static_cast<int32_t>(i), static_cast<int32_t>(i - W));
	}
	int count = 0;
	std::vector<size_t> now;
	for (size_t i = 0; i < n; i++) {
		if (!core[i]) continue;
		const size_t r = static_cast<size_t>(tree.root(static_cast<int32_t>(i)));	// 根は、そのつながりの最初のピクセル
		label.pixels[i] = r == i ? count++ : label.pixels[r];
	}
	auto border = [&]() {
		now.clear();
		for (size_t i = 0; i < n; i++) {
			if (label.pixels[i] < 0) continue;
			bool open = false;
			around(i, w, h, [&](size_t j) { open = open || (label.pixels[j] < 0 && solid(j)); });
			if (open) now.push_back(i);
		}
	};
	// 2. 差が小さい所へ、近い順に広げる
	border();
	for (size_t k = 0; k < now.size(); k++) {
		const size_t i = now[k];
		around(i, w, h, [&](size_t j) {
			if (label.pixels[j] >= 0 || !solid(j) || !same(i, j)) return;
			label.pixels[j] = label.pixels[i];
			now.push_back(j);
		});
	}
	// 3. 残りは1周ずつ、となりのうち色がいちばん近い番号に入れる
	std::vector<std::pair<size_t, int32_t>> next;
	border();
	while (!now.empty()) {
		next.clear();
		for (size_t i : now) {
			around(i, w, h, [&](size_t j) {
				if (label.pixels[j] >= 0 || !solid(j)) return;
				int best = 256;
				int32_t to = -1;
				around(j, w, h, [&](size_t k) {
					const int gap = label.pixels[k] >= 0 ? color_gap(c[j], c[k]) : 256;
					if (gap < best) {
						best = gap;
						to = label.pixels[k];
					}
				});
				next.emplace_back(j, to);
			});
		}
		now.clear();
		for (const auto& [j, to] : next) {
			if (label.pixels[j] >= 0) continue;
			label.pixels[j] = to;
			now.push_back(j);
		}
	}
	// 中身の無い細い形：つながりごとに、新しい番号にする
	for (size_t i = 0; i < n; i++) {
		if (label.pixels[i] >= 0 || !solid(i)) continue;
		label.pixels[i] = count;
		now.assign(1, i);
		while (!now.empty()) {
			const size_t p = now.back();
			now.pop_back();
			around(p, w, h, [&](size_t j) {
				if (label.pixels[j] >= 0 || !solid(j)) return;
				label.pixels[j] = count;
				now.push_back(j);
			});
		}
		count++;
	}
	return count;
}

void split_color_parts(const ImageF& reach, const Image<int32_t>& label, const Image<uint32_t>& color, double min_area, Image<int32_t>& part,
					   std::vector<Part>& parts, std::vector<Source>& loose, int threads) {
	const int w = reach.width, h = reach.height;
	const size_t n = reach.pixels.size(), W = static_cast<size_t>(w);
	loose.clear();
	part = Image<int32_t>(w, h, 0);
	parts.assign(1, Part{ 0.0, 0.0, static_cast<double>(w), static_cast<double>(h), 0.0 });
	if (n == 0) return;
	auto open = [&](size_t i) { return reach.pixels[i] >= 0.5f; };
	// 計算解像度の番号。形の外に広げた所と橋は、となりの番号から広げる
	const Nearest from(w, h, label.width, label.height);
	std::vector<int32_t> id(n, -1);
	std::vector<size_t> now;
	int32_t extra = 0;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const size_t i = reach.index(x, y);
			if (!open(i)) continue;
			id[i] = label.pixels[from.at(x, y)];
			extra = std::max(extra, id[i] + 1);
			if (id[i] >= 0) now.push_back(i);
		}
	}
	for (size_t k = 0; k < now.size(); k++) {
		around(now[k], w, h, [&](size_t j) {
			if (id[j] >= 0 || !open(j)) return;
			id[j] = id[now[k]];
			now.push_back(j);
		});
	}
	for (size_t i = 0; i < n; i++)
		if (open(i) && id[i] < 0) id[i] = extra;  // どの番号ともつながっていない（下で、つながりごとに分かれる）
	// 上下左右につながった同じ番号ごとに分ける
	Joined tree(n);
	for (size_t i = 0; i < n; i++) {
		if (id[i] < 0) continue;
		if (i % W > 0 && id[i - 1] == id[i]) tree.join(static_cast<int32_t>(i), static_cast<int32_t>(i - 1));
		if (i >= W && id[i - W] == id[i]) tree.join(static_cast<int32_t>(i), static_cast<int32_t>(i - W));
	}
	struct Piece {
		double area = 0.0, r = 0.0, g = 0.0, b = 0.0;
	};
	std::vector<Piece> pieces;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const size_t i = reach.index(x, y);
			if (id[i] < 0) continue;
			const size_t r = static_cast<size_t>(tree.root(static_cast<int32_t>(i)));
			if (r == i) {
				id[i] = static_cast<int32_t>(pieces.size());
				pieces.emplace_back();
			} else {
				id[i] = id[r];
			}
			Piece& p = pieces[static_cast<size_t>(id[i])];
			const uint32_t c = color.pixels[from.at(x, y)];
			p.area += 1.0;
			p.r += c >> 16 & 255;
			p.g += c >> 8 & 255;
			p.b += c & 255;
		}
	}
	if (pieces.empty()) return;
	// 小さい物から順に、となりの似た色のかたまりに入れる
	std::vector<std::vector<int32_t>> beside(pieces.size());
	auto touch = [&](size_t i, size_t j) {
		if (id[i] < 0 || id[j] < 0 || id[i] == id[j]) return;
		for (const auto& [a, b] : { std::pair(id[i], id[j]), std::pair(id[j], id[i]) }) {
			auto& list = beside[static_cast<size_t>(a)];
			if (list.empty() || list.back() != b) list.push_back(b);
		}
	};
	for (size_t i = 0; i < n; i++) {
		if (i % W > 0) touch(i, i - 1);
		if (i >= W) touch(i, i - W);
	}
	for (auto& list : beside) {
		std::sort(list.begin(), list.end());
		list.erase(std::unique(list.begin(), list.end()), list.end());
	}
	Joined merged(pieces.size());
	std::vector<int32_t> order(pieces.size());
	std::iota(order.begin(), order.end(), 0);
	std::stable_sort(order.begin(), order.end(), [&](int32_t a, int32_t b) { return pieces[static_cast<size_t>(a)].area < pieces[static_cast<size_t>(b)].area; });
	size_t left = pieces.size();
	for (int32_t k : order) {
		const size_t me = static_cast<size_t>(merged.root(k));
		const bool many = left > static_cast<size_t>(kMaxParts);  // 多すぎるときは、小さくない物もまとめる
		if (pieces[me].area >= min_area && !many) {
			if (pieces[static_cast<size_t>(k)].area >= min_area) break;	 // ここから先は大きい
			continue;
		}
		double best = std::numeric_limits<double>::infinity();
		int32_t to = -1;
		const Piece& a = pieces[me];
		for (int32_t q : beside[me]) {
			const int32_t r = merged.root(q);
			if (static_cast<size_t>(r) == me) continue;
			const Piece& b = pieces[static_cast<size_t>(r)];
			const double gap = std::max({ std::abs(a.r / a.area - b.r / b.area), std::abs(a.g / a.area - b.g / b.area), std::abs(a.b / a.area - b.b / b.area) });
			if (gap < best) {
				best = gap;
				to = r;
			}
		}
		if (to < 0) continue;  // となりが無い
		const Piece sum{ a.area + pieces[static_cast<size_t>(to)].area, a.r + pieces[static_cast<size_t>(to)].r, a.g + pieces[static_cast<size_t>(to)].g,
						 a.b + pieces[static_cast<size_t>(to)].b };
		merged.join(static_cast<int32_t>(me), to);
		const size_t root = static_cast<size_t>(merged.root(to));
		pieces[root] = sum;
		// まとめた物のとなりは、どちらかのとなり（長い方へ短い方を足す）
		auto& near = beside[root];
		auto& other = beside[root == me ? static_cast<size_t>(to) : me];
		if (near.size() < other.size()) near.swap(other);
		near.insert(near.end(), other.begin(), other.end());
		std::vector<int32_t>().swap(other);
		left--;
	}
	// 出てきた順に番号を付け直す
	std::vector<int32_t> number(pieces.size(), -1);
	const double inf = std::numeric_limits<double>::infinity();
	parts.clear();
	int32_t count = 0;
	Image<uint8_t> mask(w, h, 0);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const size_t i = reach.index(x, y);
			if (id[i] < 0) continue;
			mask.pixels[i] = 1;
			int32_t& k = number[static_cast<size_t>(merged.root(id[i]))];
			if (k < 0) {
				k = count++;
				if (k < kMaxParts) parts.push_back(Part{ inf, inf, -inf, -inf, 0.0 });
				else loose.push_back(Source{ x + 0.5, y + 0.5, 1.0, 0.0, kMaxParts - 1 });
			}
			id[i] = std::min(k, kMaxParts - 1);
			parts[static_cast<size_t>(id[i])].add(x, y);
		}
	}
	Image<int32_t> nearest;
	nearest_marked(mask, nearest, threads);
	parallel_for(h, threads, [&](int y0, int y1) {
		const size_t e = static_cast<size_t>(y1) * W;
		for (size_t i = static_cast<size_t>(y0) * W; i < e; i++) part.pixels[i] = id[static_cast<size_t>(nearest.pixels[i])];
	});
	measure_part_colors(reach, part, color, parts);
}

void measure_part_colors(const ImageF& reach, const Image<int32_t>& part, const Image<uint32_t>& color, std::vector<Part>& parts) {
	const int w = reach.width, h = reach.height;
	struct Sum {
		double r = 0.0, g = 0.0, b = 0.0, n = 0.0;
	};
	std::vector<Sum> sum(parts.size());
	const Nearest from(w, h, color.width, color.height);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const size_t i = reach.index(x, y);
			if (reach.pixels[i] < 0.5f) continue;
			Sum& s = sum[static_cast<size_t>(part.pixels[i])];
			const uint32_t c = color.pixels[from.at(x, y)];
			s.r += c >> 16 & 255;
			s.g += c >> 8 & 255;
			s.b += c & 255;
			s.n += 1.0;
		}
	}
	for (size_t p = 0; p < parts.size(); p++) {
		const double k = 1.0 / (255.0 * std::max(sum[p].n, 1.0));
		parts[p].r = sum[p].r * k;
		parts[p].g = sum[p].g * k;
		parts[p].b = sum[p].b * k;
	}
}

void group_same_color(std::vector<Part>& parts, double diff) {
	std::vector<size_t> order(parts.size());
	std::iota(order.begin(), order.end(), size_t{ 0 });
	std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return parts[a].area > parts[b].area; });
	std::vector<size_t> first;	// group ごとの、いちばん広いかたまり
	for (size_t i : order) {
		Part& p = parts[i];
		double best = diff;
		p.group = -1;
		for (size_t g = 0; g < first.size(); g++) {
			const Part& q = parts[first[g]];
			const double gap = std::max({ std::abs(p.r - q.r), std::abs(p.g - q.g), std::abs(p.b - q.b) });
			if (gap < best) {
				best = gap;
				p.group = static_cast<int>(g);
			}
		}
		if (p.group >= 0) continue;
		p.group = static_cast<int>(first.size());
		first.push_back(i);
	}
}

} // namespace af2
