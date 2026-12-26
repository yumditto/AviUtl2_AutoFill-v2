#include "core/speed_map.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/distance.h"
#include "core/noise.h"
#include "core/parallel.h"

namespace af2 {

namespace {

double smoothstep(double e0, double e1, double x) {
	if (e1 <= e0) return x >= e1 ? 1.0 : 0.0;
	const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
	return t * t * (3.0 - 2.0 * t);
}

// 4近傍でつながった所ごとの最大値（形の太さの目安）
void region_max(const Image<uint8_t>& mask, const ImageF& d, ImageF& out) {
	const int w = mask.width, h = mask.height;
	out = ImageF(w, h, 0.0f);
	std::vector<int> label(mask.pixels.size(), -1);
	std::vector<int> stack;
	std::vector<int> members;
	for (int start = 0; start < static_cast<int>(mask.pixels.size()); start++) {
		if (!mask.pixels[static_cast<size_t>(start)] || label[static_cast<size_t>(start)] >= 0) continue;
		members.clear();
		stack.assign(1, start);
		label[static_cast<size_t>(start)] = start;
		float m = 0.0f;
		while (!stack.empty()) {
			const int i = stack.back();
			stack.pop_back();
			members.push_back(i);
			m = std::max(m, d.pixels[static_cast<size_t>(i)]);
			const int x = i % w, y = i / w;
			const int nb[4][2] = { { x + 1, y }, { x - 1, y }, { x, y + 1 }, { x, y - 1 } };
			for (auto& n : nb) {
				if (n[0] < 0 || n[1] < 0 || n[0] >= w || n[1] >= h) continue;
				const int j = n[1] * w + n[0];
				if (!mask.pixels[static_cast<size_t>(j)] || label[static_cast<size_t>(j)] >= 0) continue;
				label[static_cast<size_t>(j)] = start;
				stack.push_back(j);
			}
		}
		for (int i : members) out.pixels[static_cast<size_t>(i)] = m;
	}
}

} // namespace

void shape_depth(const ImageF& alpha, ImageF& depth, int threads) {
	Image<uint8_t> inside(alpha.width, alpha.height);
	for (size_t i = 0; i < alpha.pixels.size(); i++) inside.pixels[i] = alpha.pixels[i] >= 0.5f;
	distance_to_outside(inside, depth, threads);
}

void border_slow_from(const ImageF& depth, const BorderSlowParams& p, ImageF& out, int threads) {
	out = ImageF(depth.width, depth.height);
	const float e = static_cast<float>(std::max(p.erode, 0.0));
	for (size_t i = 0; i < depth.pixels.size(); i++) out.pixels[i] = depth.pixels[i] > e ? 1.0f : 0.0f;
	blur(out, std::max(p.blur, 0.0), threads);
}

void border_slow_map(const ImageF& alpha, const BorderSlowParams& p, ImageF& out, int threads) {
	ImageF depth;
	shape_depth(alpha, depth, threads);
	border_slow_from(depth, p, out, threads);
}

void flow_shape(const ImageF& alpha, const ImageF& luma, const FlowParams& p, FlowShape& out, int threads) {
	const int w = alpha.width, h = alpha.height;
	ImageF& d = out.depth;
	Image<uint8_t>& region = out.region;
	region = Image<uint8_t>(w, h, 1);
	if (p.outline == Outline::Alpha) {
		for (size_t i = 0; i < alpha.pixels.size(); i++) region.pixels[i] = alpha.pixels[i] >= static_cast<float>(p.threshold);
		distance_to_outside(region, d, threads);
	} else {
		// なめらかにした輝度の、勾配の大きい所を輪郭にする
		ImageF l = luma;
		blur(l, std::max(p.smoothness, 0.0), threads);
		Image<uint8_t> edges(w, h, 0);
		for (int y = 1; y + 1 < h; y++) {
			for (int x = 1; x + 1 < w; x++) {
				const float gx = l.at(x + 1, y) - l.at(x - 1, y);
				const float gy = l.at(x, y + 1) - l.at(x, y - 1);
				edges.at(x, y) = std::sqrt(gx * gx + gy * gy) * 0.5f >= static_cast<float>(p.threshold) * 0.25f;
			}
		}
		distance_to_marked(edges, d, threads);
		for (size_t i = 0; i < alpha.pixels.size(); i++) region.pixels[i] = alpha.pixels[i] > 0.0f;
	}
	region_max(region, d, out.thick);
}

void flow_from(const FlowShape& shape, const FlowParams& p, ImageF& out) {
	const ImageF& d = shape.depth;
	out = ImageF(d.width, d.height, 1.0f);
	const int lines = std::max(p.lines, 1);
	const double lw = std::clamp(p.line_width, 0.0, 1.0);
	const double soft = std::clamp(p.softness, 0.0, 1.0);
	for (size_t i = 0; i < d.pixels.size(); i++) {
		if (!shape.region.pixels[i]) continue;
		const double inset = std::max(p.inset, 0.0);
		const double depth = std::max(static_cast<double>(d.pixels[i]) - inset, 0.0);
		const double full = std::max(static_cast<double>(shape.thick.pixels[i]) - inset, 1e-6);
		const double u = std::clamp(depth / full, 0.0, 1.0);
		const double band = u * lines;
		const double f = band - std::floor(band);
		const double v = 1.0 - std::fabs(2.0 * f - 1.0);  // 筋の中心で1、境目で0
		// 筋の幅：v が 1−幅 より上が筋。やわらかさで境目をぼかす
		const double edge = 1.0 - lw;
		const double half = 0.5 * soft * std::max(lw, 1e-3);
		double m = lw <= 0.0 ? 0.0 : smoothstep(edge - half, edge + half, v);
		if (p.invert) m = 1.0 - m;
		out.pixels[i] = static_cast<float>(m);
	}
}

void flow_map(const ImageF& alpha, const ImageF& luma, const FlowParams& p, ImageF& out, int threads) {
	FlowShape shape;
	flow_shape(alpha, luma, p, shape, threads);
	flow_from(shape, p, out);
}

void turbulence_grid(int width, int height, double step, double cx, double cy, const TurbulenceParams& p, ImageF& out, int threads) {
	out = ImageF(width, height);
	const FractalNoise noise(p.seed ^ 0x7a3c9e11u);	 // ノイズ始点と同じシードでも違う模様にする
	const double inv = 1.0 / std::max(p.scale, 1e-3);
	const double z = p.evolution / 360.0;
	parallel_for(height, threads, [&](int j0, int j1) {
		for (int j = j0; j < j1; j++) {
			const double y = (j * step - cy) * inv;
			for (int i = 0; i < width; i++) {
				const double x = (i * step - cx) * inv;
				out.at(i, j) = static_cast<float>(std::clamp(noise.value01(x, y, z, p.complexity, p.contrast) + p.brightness, 0.0, 1.0));
			}
		}
	});
}

void turbulence_map(int width, int height, const TurbulenceParams& p, ImageF& out, int threads) {
	turbulence_grid(width, height, 1.0, width * 0.5 - 0.5, height * 0.5 - 0.5, p, out, threads);
}

void layer_map(int width, int height, const ImageF& value, ImageF& out) {
	out = ImageF(width, height, 1.0f);
	const int dx = value.width / 2 - width / 2;
	const int dy = value.height / 2 - height / 2;
	for (int j = 0; j < height; j++)
		for (int i = 0; i < width; i++)
			if (value.inside(i + dx, j + dy)) out.at(i, j) = std::clamp(value.at(i + dx, j + dy), 0.0f, 1.0f);
}

void multiply_into(ImageF& m, const ImageF& map) {
	if (m.empty()) {
		m = map;
		return;
	}
	for (size_t i = 0; i < m.pixels.size() && i < map.pixels.size(); i++) m.pixels[i] *= map.pixels[i];
}

void apply_speed_map(ImageF& speed, const ImageF& m, double influence, int threads) {
	if (m.empty()) return;
	const double k = 1.5 * influence / 100.0;
	const size_t n = std::min(speed.pixels.size(), m.pixels.size());
	const int rows = std::max(speed.height, 1);
	const size_t row = n / static_cast<size_t>(rows) + 1;
	parallel_for(rows, threads, [&](int y0, int y1) {
		const size_t e = std::min(n, static_cast<size_t>(y1) * row);
		for (size_t i = static_cast<size_t>(y0) * row; i < e; i++) {
			if (!(speed.pixels[i] > 0.0f)) continue;  // 通れない所は0のまま
			const double s = std::exp(-k * (1.0 - std::clamp(static_cast<double>(m.pixels[i]), 0.0, 1.0)));
			speed.pixels[i] = static_cast<float>(speed.pixels[i] * s);
		}
	});
}

} // namespace af2
