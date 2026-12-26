#include "core/bridge.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <unordered_map>
#include <utility>

#include "core/arrival.h"
#include "core/distance.h"

namespace af2 {

namespace {

Image<uint8_t> shape_mask(const ImageF& alpha) {
	Image<uint8_t> m(alpha.width, alpha.height, 0);
	for (size_t i = 0; i < alpha.pixels.size(); i++) m.pixels[i] = alpha.pixels[i] >= 0.5f ? 1 : 0;
	return m;
}

struct UnionFind {
	std::vector<int> parent;
	explicit UnionFind(int n) : parent(static_cast<size_t>(n)) { std::iota(parent.begin(), parent.end(), 0); }
	int find(int a) {
		while (parent[static_cast<size_t>(a)] != a) {
			parent[static_cast<size_t>(a)] = parent[static_cast<size_t>(parent[static_cast<size_t>(a)])];
			a = parent[static_cast<size_t>(a)];
		}
		return a;
	}
	int add() {
		parent.push_back(static_cast<int>(parent.size()));
		return parent.back();
	}
	bool unite(int a, int b) {
		a = find(a);
		b = find(b);
		if (a == b) return false;
		parent[static_cast<size_t>(b)] = a;
		return true;
	}
};

} // namespace

// 横に続く所を1つの帯として、上の行の帯とつなぐ
int label_components(const Image<uint8_t>& mask, std::vector<int32_t>& label) {
	const int w = mask.width, h = mask.height;
	struct Run {
		int y, x0, x1;	// [x0, x1)
	};
	std::vector<Run> runs;
	UnionFind uf(0);
	size_t prev0 = 0, prev1 = 0;  // 上の行の帯の範囲
	for (int y = 0; y < h; y++) {
		const uint8_t* m = &mask.pixels[static_cast<size_t>(y) * w];
		const size_t cur0 = runs.size();
		size_t p = prev0;
		for (int x = 0; x < w;) {
			if (!m[x]) {
				x++;
				continue;
			}
			const int x0 = x;
			while (x < w && m[x]) x++;
			const int id = uf.add();
			runs.push_back(Run{ y, x0, x });
			// 斜めも隣なので、1px 広げて重なる帯とつなぐ
			while (p < prev1 && runs[p].x1 < x0) p++;
			for (size_t q = p; q < prev1 && runs[q].x0 <= x; q++) uf.unite(static_cast<int>(q), id);
		}
		prev0 = cur0;
		prev1 = runs.size();
	}
	label.assign(mask.pixels.size(), -1);
	std::vector<int32_t> number(runs.size(), -1);
	int count = 0;
	for (size_t i = 0; i < runs.size(); i++) {
		int32_t& n = number[static_cast<size_t>(uf.find(static_cast<int>(i)))];
		if (n < 0) n = count++;
		const Run& r = runs[i];
		std::fill_n(&label[static_cast<size_t>(r.y) * w + r.x0], static_cast<size_t>(r.x1 - r.x0), n);
	}
	return count;
}

void expand_border(ImageF& alpha, double px, int threads) {
	if (alpha.empty() || std::abs(px) < 1e-6) return;
	const Image<uint8_t> mask = shape_mask(alpha);
	ImageF d;
	if (px > 0) {
		// 形からの距離が px 以内を足す（1px で隣が埋まる）
		distance_to_marked(mask, d, threads);
		bool any = false;
		for (uint8_t v : mask.pixels) any = any || v;
		if (!any) return;
		for (size_t i = 0; i < alpha.pixels.size(); i++)
			alpha.pixels[i] = std::max(alpha.pixels[i], std::clamp(static_cast<float>(px + 1.0 - d.pixels[i]), 0.0f, 1.0f));
	} else {
		// 外からの距離が |px| 以内を削る
		distance_to_outside(mask, d, threads);
		const float e = static_cast<float>(-px);
		for (size_t i = 0; i < alpha.pixels.size(); i++)
			alpha.pixels[i] = std::min(alpha.pixels[i], std::clamp(d.pixels[i] - e, 0.0f, 1.0f));
	}
}

AutoBridgeStats auto_bridges(const ImageF& alpha, double max_distance, std::vector<Segment>& out, int threads) {
	AutoBridgeStats st;
	out.clear();
	const int w = alpha.width, h = alpha.height;
	if (w <= 0 || h <= 0) return st;
	const Image<uint8_t> mask = shape_mask(alpha);
	std::vector<int32_t> label;
	st.components = label_components(mask, label);
	if (st.components <= 1) return st;

	// どの形に近いか（ボロノイ）。隣り合うピクセルの近い形が違えば、その2点を隙間の候補にする
	Image<int32_t> nearest;
	nearest_marked(mask, nearest, threads);
	struct Gap {
		double length;
		int a, b;
		int32_t pa, pb;
	};
	std::unordered_map<uint64_t, Gap> best;
	auto consider = [&](int32_t na, int32_t nb) {
		if (na == nb || na < 0 || nb < 0) return;
		int a = label[static_cast<size_t>(na)], b = label[static_cast<size_t>(nb)];
		if (a == b) return;
		if (a > b) {
			std::swap(a, b);
			std::swap(na, nb);
		}
		const double dx = (na % w) - (nb % w), dy = (na / w) - (nb / w);
		const double len = std::sqrt(dx * dx + dy * dy);
		const uint64_t key = (static_cast<uint64_t>(a) << 32) | static_cast<uint32_t>(b);
		auto it = best.find(key);
		if (it == best.end() || len < it->second.length) best[key] = Gap{ len, a, b, na, nb };
	};
	for (int y = 0; y < h; y++) {
		const int32_t* n = &nearest.pixels[static_cast<size_t>(y) * w];
		for (int x = 0; x < w; x++) {
			if (x + 1 < w) consider(n[x], n[x + 1]);
			if (y + 1 < h) consider(n[x], n[x + w]);
		}
	}
	std::vector<Gap> gaps;
	gaps.reserve(best.size());
	for (const auto& kv : best) gaps.push_back(kv.second);
	std::sort(gaps.begin(), gaps.end(), [](const Gap& l, const Gap& r) {
		if (l.length != r.length) return l.length < r.length;
		if (l.a != r.a) return l.a < r.a;
		return l.b < r.b;
	});
	UnionFind uf(st.components);
	for (const auto& g : gaps) {
		if (max_distance > 0.0 && g.length > max_distance) break;
		if (!uf.unite(g.a, g.b)) continue;
		out.push_back(Segment{ (g.pa % w) + 0.5, (g.pa / w) + 0.5, (g.pb % w) + 0.5, (g.pb / w) + 0.5 });
	}
	st.bridges = static_cast<int>(out.size());
	return st;
}

void draw_segments(const std::vector<Segment>& segments, double thickness, ImageF& bridge) {
	const double r = std::max(thickness, 0.0) * 0.5;
	for (const auto& s : segments) {
		const int x0 = std::max(0, static_cast<int>(std::floor(std::min(s.x0, s.x1) - r - 1)));
		const int x1 = std::min(bridge.width - 1, static_cast<int>(std::ceil(std::max(s.x0, s.x1) + r + 1)));
		const int y0 = std::max(0, static_cast<int>(std::floor(std::min(s.y0, s.y1) - r - 1)));
		const int y1 = std::min(bridge.height - 1, static_cast<int>(std::ceil(std::max(s.y0, s.y1) + r + 1)));
		const double vx = s.x1 - s.x0, vy = s.y1 - s.y0;
		const double len2 = vx * vx + vy * vy;
		for (int y = y0; y <= y1; y++) {
			for (int x = x0; x <= x1; x++) {
				const double px = x + 0.5 - s.x0, py = y + 0.5 - s.y0;
				const double t = len2 > 0 ? std::clamp((px * vx + py * vy) / len2, 0.0, 1.0) : 0.0;
				const double dx = px - t * vx, dy = py - t * vy;
				const double d = std::sqrt(dx * dx + dy * dy);
				const float v = static_cast<float>(std::clamp(r + 0.5 - d, 0.0, 1.0));
				float& o = bridge.at(x, y);
				o = std::max(o, v);
			}
		}
	}
}

void place_centered(int width, int height, const ImageF& value, ImageF& out) {
	// 速度マップのレイヤー（layer_map）と同じ置き方
	out = ImageF(width, height, 0.0f);
	const int dx = value.width / 2 - width / 2;
	const int dy = value.height / 2 - height / 2;
	for (int j = 0; j < height; j++)
		for (int i = 0; i < width; i++)
			if (value.inside(i + dx, j + dy)) out.at(i, j) = std::clamp(value.at(i + dx, j + dy), 0.0f, 1.0f);
}

void add_bridge(ImageF& alpha, const ImageF& bridge) {
	if (bridge.empty()) return;
	for (size_t i = 0; i < alpha.pixels.size() && i < bridge.pixels.size(); i++) alpha.pixels[i] = std::max(alpha.pixels[i], bridge.pixels[i]);
}

void bridge_corners(const ImageF& shape, const ImageF& wall, ImageF& bridge) {
	const int w = shape.width, h = shape.height;
	auto solid = [&](size_t i) { return shape.pixels[i] >= 0.5f || bridge.pixels[i] >= 0.5f; };
	auto shut = [&](size_t i) { return shape.pixels[i] < kMinCover && bridge.pixels[i] < kMinCover; };
	std::vector<std::pair<int, int>> next;
	// (x, y) を左上とする 2×2。斜めの2つが形で、ほかの2つがどちらも通れなければ、その2つに橋を置く
	auto visit = [&](int x, int y) {
		const size_t a = shape.index(x, y), b = a + 1, c = a + static_cast<size_t>(w), d = c + 1;
		const bool down = solid(a) && solid(d) && shut(b) && shut(c), up = solid(b) && solid(c) && shut(a) && shut(d);
		if (!down && !up) return;
		const size_t p = down ? b : a, q = down ? c : d;
		if (!wall.empty() && (wall.pixels[p] >= 0.5f || wall.pixels[q] >= 0.5f)) return;
		bridge.pixels[p] = bridge.pixels[q] = 1.0f;
		// 置いた橋が、まわりの別の形に角で触れることもある
		for (int j = std::max(y - 1, 0); j <= std::min(y + 1, h - 2); j++)
			for (int i = std::max(x - 1, 0); i <= std::min(x + 1, w - 2); i++) next.emplace_back(i, j);
	};
	for (int y = 0; y + 1 < h; y++) {
		for (int x = 0; x + 1 < w; x++) {
			visit(x, y);
			while (!next.empty()) {
				const auto [i, j] = next.back();
				next.pop_back();
				visit(i, j);
			}
		}
	}
}

void drop_loose_bridge(const ImageF& shape, ImageF& bridge) {
	const int w = shape.width, h = shape.height;
	auto open = [&](size_t i) { return shape.pixels[i] >= kMinCover || bridge.pixels[i] >= kMinCover; };
	std::vector<uint8_t> seen(shape.pixels.size(), 0);
	std::vector<size_t> next;
	for (size_t i = 0; i < shape.pixels.size(); i++) {
		if (shape.pixels[i] < 0.5f) continue;
		seen[i] = 1;
		if (bridge.pixels[i] >= kMinCover) next.push_back(i);
	}
	// 形に重なる橋と、形の隣の橋から広げる
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const size_t i = shape.index(x, y);
			if (seen[i] || !open(i)) continue;
			if ((x > 0 && shape.pixels[i - 1] >= 0.5f) || (x + 1 < w && shape.pixels[i + 1] >= 0.5f) || (y > 0 && shape.at(x, y - 1) >= 0.5f) ||
				(y + 1 < h && shape.at(x, y + 1) >= 0.5f)) {
				seen[i] = 1;
				next.push_back(i);
			}
		}
	}
	while (!next.empty()) {
		const size_t i = next.back();
		next.pop_back();
		const int x = static_cast<int>(i % static_cast<size_t>(w)), y = static_cast<int>(i / static_cast<size_t>(w));
		auto visit = [&](size_t j) {
			if (seen[j] || !open(j)) return;
			seen[j] = 1;
			next.push_back(j);
		};
		if (x > 0) visit(i - 1);
		if (x + 1 < w) visit(i + 1);
		if (y > 0) visit(i - static_cast<size_t>(w));
		if (y + 1 < h) visit(i + static_cast<size_t>(w));
	}
	for (size_t i = 0; i < seen.size(); i++)
		if (!seen[i]) bridge.pixels[i] = 0.0f;
}

} // namespace af2
