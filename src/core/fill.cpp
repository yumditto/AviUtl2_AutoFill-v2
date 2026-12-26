#include "core/fill.h"

#include <algorithm>
#include <cmath>

#include "core/half.h"

namespace af2 {

void build_gradient_lut(std::vector<GradientStop> stops, int n, std::vector<float>& rgba, ColorSpace space) {
	rgba.assign(static_cast<size_t>(std::max(n, 1)) * 4, 1.0f);
	if (stops.empty() || n <= 0) return;
	bool same = true;
	for (const auto& s : stops) same = same && s.pos == stops.front().pos;
	if (same && stops.size() > 1) {
		for (size_t i = 0; i < stops.size(); i++) stops[i].pos = static_cast<float>(i) / static_cast<float>(stops.size() - 1);
	}
	std::stable_sort(stops.begin(), stops.end(), [](const GradientStop& a, const GradientStop& b) { return a.pos < b.pos; });
	for (int i = 0; i < n; i++) {
		const float u = n > 1 ? static_cast<float>(i) / static_cast<float>(n - 1) : 0.0f;
		GradientStop c = stops.front();
		if (u >= stops.back().pos) {
			c = stops.back();
		} else if (u > stops.front().pos) {
			for (size_t k = 1; k < stops.size(); k++) {
				if (u <= stops[k].pos) {
					const auto& a = stops[k - 1];
					const auto& b = stops[k];
					const float w = b.pos > a.pos ? (u - a.pos) / (b.pos - a.pos) : 1.0f;
					const float from[3] = { a.r, a.g, a.b }, to[3] = { b.r, b.g, b.b };
					float mixed[3];
					mix_color(space, from, to, w, mixed);
					c = GradientStop{ u, mixed[0], mixed[1], mixed[2], a.a + (b.a - a.a) * w };
					break;
				}
			}
		}
		float* p = &rgba[static_cast<size_t>(i) * 4];
		p[0] = c.r;
		p[1] = c.g;
		p[2] = c.b;
		p[3] = c.a;
	}
}

void build_sec_table(const std::function<double(double)>& sec_of_t, float t_scale, int n, SecTable& out) {
	n = std::max(n, 2);
	out.t_scale = t_scale > 0.0f ? t_scale : 1.0f;
	out.sec.resize(static_cast<size_t>(n));
	float m = 0.0f;
	for (int i = 0; i < n; i++) {
		const double t = static_cast<double>(i) / (n - 1) * out.t_scale;
		out.sec[static_cast<size_t>(i)] = static_cast<float>(sec_of_t(t));
		m = std::max(m, std::abs(out.sec[static_cast<size_t>(i)]));
	}
	out.sec_scale = m > 1e-6f ? m : 1.0f;
}

float sec_lookup(const SecTable& table, float t) {
	const int n = static_cast<int>(table.sec.size());
	if (n == 0) return 0.0f;
	const float x = std::clamp(t / table.t_scale, 0.0f, 1.0f) * static_cast<float>(n - 1);
	const int i = std::min(static_cast<int>(x), n - 2);
	const float w = x - static_cast<float>(i);
	return table.sec[static_cast<size_t>(i)] + (table.sec[static_cast<size_t>(i) + 1] - table.sec[static_cast<size_t>(i)]) * w;
}

float gradient_u(Mapping mapping, float now_sec, float sec_t, float t_now, float t, float t_min, float duration) {
	const float d = std::max(duration, 1e-4f);
	float u = 0.0f;
	switch (mapping) {
	case Mapping::Trail: u = (now_sec - sec_t) / d; break;
	case Mapping::Order: u = sec_t / d; break;
	case Mapping::Fit: u = t_now > t_min ? (t_now - t) / (t_now - t_min) : 1.0f; break;
	}
	return std::clamp(u, 0.0f, 1.0f);
}

float front_cover(float t_now, float t, float f, bool antialias, float edge_blur) {
	const float px = (t_now - t) * f;	 // 先端からの距離（px）
	if (edge_blur > 0.0f) return std::clamp(px / edge_blur + 0.5f, 0.0f, 1.0f);
	if (antialias) return std::clamp(px + 0.5f, 0.0f, 1.0f);
	return t <= t_now ? 1.0f : 0.0f;
}

std::vector<Band> make_bands(double now_sec, double start_pct, double end_pct, int repeat, double duration,
							 const std::function<double(double)>& t_of_sec) {
	std::vector<Band> bands;
	const double d = std::max(duration, 1e-4);
	repeat = std::clamp(repeat, 1, kMaxBands);
	for (int k = 0; k < repeat; k++) {
		const double s0 = start_pct / 100.0 * d + k * d;
		Band b;
		b.t_start = static_cast<float>(t_of_sec(now_sec - s0));
		// まだ始まっていない帯（t が0以下）は空にする。始点の中は T = 0 なので、そのままだと点が出る
		if (b.t_start <= 0.0f) b.t_start = -1e30f;
		b.t_end = end_pct > 0.0 ? static_cast<float>(t_of_sec(now_sec - (end_pct / 100.0 * d + k * d))) : -1e30f;
		bands.push_back(b);
	}
	return bands;
}

namespace {
float edge(float px, bool antialias, float edge_blur) {
	if (edge_blur > 0.0f) return std::clamp(px / edge_blur + 0.5f, 0.0f, 1.0f);
	if (antialias) return std::clamp(px + 0.5f, 0.0f, 1.0f);
	return px >= 0.0f ? 1.0f : 0.0f;
}
} // namespace

float tip_pattern_cover(float c, float x, float y, const TipStyle& tip, bool antialias) {
	if (c <= 0.0f) return 0.0f;
	if (c >= 1.0f) return 1.0f;
	const float size = std::max(tip.size, 1.0f);
	auto soft = [&](float px) { return antialias ? std::clamp(px + 0.5f, 0.0f, 1.0f) : (px >= 0.0f ? 1.0f : 0.0f); };
	if (tip.pattern == TipPattern::Dither) {
		// 4×4 の組織的ディザ（大きさ px のマス）
		static const int kBayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
		const int cx = static_cast<int>(std::floor(x / size)) & 3, cy = static_cast<int>(std::floor(y / size)) & 3;
		return c > (kBayer[cy * 4 + cx] + 0.5f) / 16.0f ? 1.0f : 0.0f;
	}
	const float a = tip.angle_deg * 3.14159265f / 180.0f;
	const float ca = std::cos(a), sa = std::sin(a);
	const float u = (x * ca + y * sa) / size, v = (-x * sa + y * ca) / size;
	const float fv = v - std::floor(v) - 0.5f;
	if (tip.pattern == TipPattern::Lines) return soft((c * 0.5f - std::fabs(fv)) * size);
	// 網点：円の面積が c になる半径（マスに収まる c ≦ π/4 まで）。その先は角（0.7071）まで直線で広げる
	const float fu = u - std::floor(u) - 0.5f;
	const float d = std::sqrt(fu * fu + fv * fv);
	const float r = c <= 0.785398f ? std::sqrt(c / 3.14159265f) : 0.5f + (c - 0.785398f) / (1.0f - 0.785398f) * 0.20711f;
	return soft((r - d) * size);
}

float band_cover(float t, float f, float grow, const std::vector<Band>& bands, bool antialias, float edge_blur, const TipStyle* tip, float x,
				 float y) {
	const bool use_tip = tip && tip->width > 0.0f;
	float c = 0.0f;
	for (const auto& b : bands) {
		const float d = (b.t_start - t) * f + grow;	 // 先端からの px（後ろが正）
		const float front = use_tip ? tip_pattern_cover(d / tip->width, x, y, *tip, antialias) : edge(d, antialias, edge_blur);
		const float back = b.t_end > -1e29f ? edge((b.t_end - t) * f - grow, antialias, edge_blur) : 0.0f;
		c = std::max(c, front * (1.0f - back));
	}
	return c;
}

namespace {
float blend_channel(Blend mode, float cb, float cs) {	// cb = 下、cs = 上（アルファで割った値）
	switch (mode) {
	case Blend::Add: return std::min(cb + cs, 1.0f);
	case Blend::Sub: return std::max(cb - cs, 0.0f);
	case Blend::Mul: return cb * cs;
	case Blend::Screen: return cb + cs - cb * cs;
	case Blend::Overlay: return cb <= 0.5f ? 2.0f * cb * cs : 1.0f - 2.0f * (1.0f - cb) * (1.0f - cs);
	case Blend::Lighten: return std::max(cb, cs);
	case Blend::Darken: return std::min(cb, cs);
	case Blend::Diff: return std::abs(cb - cs);
	default: return cs;
	}
}
} // namespace

Rgba blend(const Rgba& acc, const Rgba& layer, Blend mode, float opacity) {
	const float o = std::clamp(opacity, 0.0f, 1.0f);
	const Rgba l{ layer.r * o, layer.g * o, layer.b * o, layer.a * o };
	if (mode == Blend::Silhouette) return Rgba{ acc.r * (1 - l.a), acc.g * (1 - l.a), acc.b * (1 - l.a), acc.a * (1 - l.a) };
	if (mode == Blend::Stencil) {
		// ステンシル：下を上の形の中だけ残す（不透明度0なら下はそのまま）
		const float k = 1.0f - o + layer.a * o;
		return Rgba{ acc.r * k, acc.g * k, acc.b * k, acc.a * k };
	}
	if (mode == Blend::Normal) return Rgba{ l.r + acc.r * (1 - l.a), l.g + acc.g * (1 - l.a), l.b + acc.b * (1 - l.a), l.a + acc.a * (1 - l.a) };
	// 分けられる合成：結果 =（1 − 上a）× 下 +（1 − 下a）× 上 + 上a × 下a × B(下, 上)
	auto un = [](float c, float a) { return a > 1e-6f ? c / a : 0.0f; };
	const float ab = acc.a, as = l.a;
	auto mix = [&](float cbp, float csp) {
		const float b = blend_channel(mode, un(cbp, ab), un(csp, as));
		return (1 - as) * cbp + (1 - ab) * csp + as * ab * b;
	};
	return Rgba{ mix(acc.r, l.r), mix(acc.g, l.g), mix(acc.b, l.b), as + ab * (1 - as) };
}

void split_half(float u, uint16_t& hi, uint16_t& lo) {
	hi = float_to_half(u);
	lo = float_to_half((u - half_to_float(hi)) * kLoScale);
}

} // namespace af2
