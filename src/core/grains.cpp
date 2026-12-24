#include "core/grains.h"

#include <algorithm>
#include <cmath>

#include "core/fmm.h"
#include "core/half.h"

namespace af2 {

namespace {

constexpr double kPi = 3.14159265358979323846;

float hash01(int x, int y, uint32_t seed) {
	uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	h ^= h >> 16;
	return static_cast<float>(h) / 4294967295.0f;
}

// 色とりどり：明るくて濃い色
void mixed_color(float r, float* rgb) {
	static const float kColors[7][3] = { { 1.0f, 0.36f, 0.40f }, { 1.0f, 0.72f, 0.20f }, { 0.98f, 0.92f, 0.35f }, { 0.35f, 0.85f, 0.50f },
										 { 0.30f, 0.70f, 1.0f }, { 0.62f, 0.48f, 1.0f }, { 1.0f, 0.52f, 0.80f } };
	const int k = std::clamp(static_cast<int>(r * 7.0f), 0, 6);
	for (int i = 0; i < 3; i++) rgb[i] = kColors[k][i];
}

} // namespace

double grain_reach(const GrainParams& p) {
	if (!(p.amount > 0.0)) return 0.0;
	const double longest = p.size * (p.kind == GrainKind::Spark ? 3.0 : 1.5);
	return p.distance + std::abs(p.fall) + longest + 2.0;
}

void grain_sites(const uint8_t* alpha, int w, int h, const std::function<float(size_t)>& t_of, const std::function<int(size_t)>& part_of, const GrainParams& p,
				 std::vector<GrainSite>& out, int solid_from) {
	out.clear();
	if (!(p.amount > 0.0) || w <= 0 || h <= 0) return;
	const double area = static_cast<double>(w) * h;
	double gap = std::max(p.size, 1.0) * 1.3 / std::sqrt(p.amount);
	gap = std::max({ gap, 1.0, std::sqrt(area / static_cast<double>(kMaxGrainSites)) });
	auto index = [w](int x, int y) { return static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x); };
	auto solid = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && alpha[index(x, y)] >= solid_from; };
	const int nx = static_cast<int>(std::ceil(w / gap)), ny = static_cast<int>(std::ceil(h / gap));
	for (int j = 0; j < ny; j++) {
		for (int i = 0; i < nx; i++) {
			GrainSite s;
			s.x = static_cast<float>((i + hash01(i, j, p.seed + 1u)) * gap);
			s.y = static_cast<float>((j + hash01(i, j, p.seed + 2u)) * gap);
			const int x = static_cast<int>(s.x), y = static_cast<int>(s.y);
			if (!solid(x, y)) continue;
			s.t = t_of(index(x, y));
			if (s.t == kNever) continue;
			auto at = [&](int ox, int oy) {
				if (!solid(x + ox, y + oy)) return s.t;
				const float v = t_of(index(x + ox, y + oy));
				return v == kNever ? s.t : v;
			};
			const float gx = at(2, 0) - at(-2, 0), gy = at(0, 2) - at(0, -2), g = std::hypot(gx, gy);
			if (g > 1e-4f) {
				s.dx = gx / g;
				s.dy = gy / g;
			} else {
				const double a = hash01(i, j, p.seed + 3u) * 2.0 * kPi;
				s.dx = static_cast<float>(std::cos(a));
				s.dy = static_cast<float>(std::sin(a));
			}
			s.part = part_of(index(x, y));
			for (int k = 0; k < 4; k++) s.rand[k] = hash01(i, j, p.seed + 11u + static_cast<uint32_t>(k) * 5u);
			out.push_back(s);
		}
	}
	std::stable_sort(out.begin(), out.end(), [](const GrainSite& a, const GrainSite& b) { return a.part != b.part ? a.part < b.part : a.t < b.t; });
}

void pose_grains(const std::vector<GrainSite>& sites, const std::vector<GrainLive>& live, const GrainParams& p, int width, int height, GrainFrame& out) {
	out = GrainFrame{};
	std::vector<TileBox> boxes;
	const double life = std::max(p.life, 0.01);
	const float half_size = static_cast<float>(std::max(p.size, 0.5) * 0.5);
	// 多すぎるときは、全体から同じ割合で間引く
	const float keep = static_cast<float>(kMaxLiveGrains) / static_cast<float>(std::max<size_t>(live.size(), 1));
	for (const GrainLive& g : live) {
		if (out.count >= kMaxLiveGrains) break;
		if (keep < 1.0f && hash01(g.site, 9, p.seed + 5u) > keep) continue;
		const GrainSite& s = sites[static_cast<size_t>(g.site)];
		const double a = g.age / (life * (0.55 + 0.45 * s.rand[3]));  // 消えるまでの割合
		if (!(a >= 0.0) || a >= 1.0) continue;
		// 勢いは空気でだんだん弱まり、落ちる速さは増える
		const double turn = (s.rand[0] - 0.5) * p.spread_deg * kPi / 180.0, co = std::cos(turn), si = std::sin(turn);
		const double dx = s.dx * co - s.dy * si, dy = s.dx * si + s.dy * co, far = p.distance * (0.3 + 0.7 * s.rand[1]);
		const double way = (1.0 - std::exp(-3.0 * a)) / 0.9502, speed = 3.0 * std::exp(-3.0 * a) / 0.9502;
		double x = s.x + dx * far * way, y = s.y + dy * far * way + p.fall * a * a;
		const double vx = dx * far * speed, vy = dy * far * speed + 2.0 * p.fall * a, v = std::hypot(vx, vy);
		double ux = v > 1e-6 ? vx / v : 1.0, uy = v > 1e-6 ? vy / v : 0.0;	 // 長い方の向き
		const double appear = std::min(a * 12.0, 1.0);
		double length = 0.0, thick = 0.0, opacity = 1.0;
		float shade = 1.0f;
		const float big = 0.45f + 0.55f * s.rand[2];
		if (p.kind == GrainKind::Drop) {
			const double r = half_size * big * (1.0 - a * a * a) * (0.4 + 0.6 * appear);
			const double stretch = 1.0 + std::min(v / (half_size * 40.0 + 1.0), 0.8);
			length = r * stretch;
			thick = r / std::sqrt(stretch);
		} else if (p.kind == GrainKind::Spark) {
			length = half_size * big * (0.8 + 3.0 * std::min(v / (p.distance * 2.0 + 1.0), 1.4)) + 0.5;
			thick = std::max(half_size * 0.42 * big, 0.8);
			opacity = 1.0 - a * a;
			// 火花は、ちらちらする
			shade = 0.7f + 0.6f * hash01(g.site, static_cast<int>(g.age * 30.0), p.seed + 77u);
		} else {
			// 紙：ひらひら回りながら落ちる
			const double phase = s.rand[2] * 2.0 * kPi, spin = phase + a * life * (s.rand[0] - 0.5) * 14.0;
			const double flip = std::cos(phase * 3.0 + g.age * (7.0 + 8.0 * s.rand[1]));
			x += std::sin(phase + g.age * 5.0) * half_size * 1.5 * way;
			ux = std::cos(spin);
			uy = std::sin(spin);
			length = half_size * (0.7 + 0.5 * s.rand[1]);
			thick = std::max(half_size * 0.7 * std::abs(flip), 0.35);
			opacity = std::min((1.0 - a) * 5.0, 1.0);
			shade = static_cast<float>(flip > 0.0 ? 1.0 : 0.72 + 0.28 * (1.0 + flip));	// 裏は少し暗い
		}
		opacity *= p.kind == GrainKind::Drop ? 1.0 : appear;
		if (!(opacity > 0.0) || !(length > 0.0)) continue;
		uint16_t q[16];
		put_split(&q[0], x, 64.0);
		put_split(&q[2], y, 64.0);
		q[4] = float_to_half(static_cast<float>(ux * length));
		q[5] = float_to_half(static_cast<float>(uy * length));
		q[6] = float_to_half(static_cast<float>(thick));
		q[7] = float_to_half(static_cast<float>(opacity));
		put_split(&q[8], s.x, 64.0);
		put_split(&q[10], s.y, 64.0);
		float rgb[3] = { 1.0f, 1.0f, 1.0f };
		if (p.tint == GrainTint::Fill && g.own) std::copy(g.rgb, g.rgb + 3, rgb);
		if (p.tint == GrainTint::Color) std::copy(p.color, p.color + 3, rgb);
		if (p.tint == GrainTint::Mix) mixed_color(hash01(g.site, 5, p.seed + 91u), rgb);
		for (int i = 0; i < 3; i++) q[12 + i] = float_to_half(rgb[i] * shade);
		q[15] = float_to_half(p.tint == GrainTint::Fill && !g.own ? 1.0f : 0.0f);
		out.data.insert(out.data.end(), q, q + 16);
		out.count++;
		const float r = static_cast<float>(std::max(length, thick) * (p.kind == GrainKind::Paper ? 1.42 : p.kind == GrainKind::Spark ? 1.3 : 1.0) + 1.5);
		boxes.push_back(TileBox{ static_cast<float>(x) - r, static_cast<float>(y) - r, static_cast<float>(x) + r, static_cast<float>(y) + r });
	}
	build_tiles(boxes, width, height, 64, out.tiles);
	out.rows = pad_table(out.data);
}

} // namespace af2
