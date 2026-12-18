#include "core/fill.h"

#include <algorithm>
#include <cmath>

#include "core/half.h"

namespace af2 {

void build_gradient_lut(std::vector<GradientStop> stops, int n, std::vector<float>& rgba) {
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
					c = GradientStop{ u, a.r + (b.r - a.r) * w, a.g + (b.g - a.g) * w, a.b + (b.b - a.b) * w, a.a + (b.a - a.a) * w };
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

void split_half(float u, uint16_t& hi, uint16_t& lo) {
	hi = float_to_half(u);
	lo = float_to_half((u - half_to_float(hi)) * kLoScale);
}

} // namespace af2
