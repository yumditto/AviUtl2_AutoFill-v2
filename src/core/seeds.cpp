#include "core/seeds.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/fmm.h"
#include "core/noise.h"
#include "core/parallel.h"

namespace af2 {

void noise_seeds(const ImageF& alpha, const NoiseSeedParams& p, const std::function<double(double)>& sec_to_t, ImageF& initial,
				 ImageF& strength, int threads) {
	const int width = alpha.width, height = alpha.height;
	initial = ImageF(width, height, kNever);
	strength = ImageF(width, height, 0.0f);
	const FractalNoise noise(p.seed);
	const double inv = 1.0 / (p.scale > 1e-3 ? p.scale : 1e-3);
	const double z = p.evolution / 360.0;
	parallel_for(height, threads, [&](int j0, int j1) {
		for (int j = j0; j < j1; j++) {
			const double oy = j + 0.5 - height * 0.5 - p.offset_y;
			for (int i = 0; i < width; i++) {
				const double ox = i + 0.5 - width * 0.5 - p.offset_x;
				strength.at(i, j) = static_cast<float>(noise.value01(ox * inv, oy * inv, z, p.complexity, p.contrast));
			}
		}
	});
	float top = 0.0f;
	for (size_t i = 0; i < alpha.pixels.size(); i++)
		if (alpha.pixels[i] >= 0.5f) top = std::max(top, strength.pixels[i]);
	parallel_for(height, threads, [&](int j0, int j1) {
		for (size_t i = static_cast<size_t>(j0) * width; i < static_cast<size_t>(j1) * width; i++)
			initial.pixels[i] = static_cast<float>(sec_to_t(std::max(static_cast<double>(top) - strength.pixels[i], 0.0) * p.duration));
	});
}

void layer_seeds(int width, int height, const ImageF& value, ImageF& initial, ImageF& strength) {
	initial = ImageF(width, height, kNever);
	strength = ImageF(width, height, 0.0f);
	const int dx = value.width / 2 - width / 2;
	const int dy = value.height / 2 - height / 2;
	for (int j = 0; j < height; j++) {
		for (int i = 0; i < width; i++) {
			const int x = i + dx, y = j + dy;
			if (!value.inside(x, y)) continue;
			const float v = value.at(x, y);
			if (v >= 0.5f) {
				initial.at(i, j) = 0.0f;
				strength.at(i, j) = 1.0f;
			}
		}
	}
}

void value_seeds(const ImageF& value, const ImageF& alpha, double duration, double contrast_percent, bool invert,
				 const std::function<double(double)>& sec_to_t, ImageF& initial, ImageF& strength) {
	initial = ImageF(value.width, value.height, kNever);
	strength = ImageF(value.width, value.height, 0.0f);
	const double k = std::max(contrast_percent, 0.0) / 100.0;
	float top = 0.0f;
	for (size_t i = 0; i < value.pixels.size(); i++) {
		if (alpha.pixels[i] < 0.5f) continue;
		double v = std::clamp(static_cast<double>(value.pixels[i]), 0.0, 1.0);
		if (invert) v = 1.0 - v;
		strength.pixels[i] = static_cast<float>(std::clamp((v - 0.5) * k + 0.5, 0.0, 1.0));
		top = std::max(top, strength.pixels[i]);
	}
	for (size_t i = 0; i < value.pixels.size(); i++)
		if (alpha.pixels[i] >= 0.5f) initial.pixels[i] = static_cast<float>(sec_to_t((static_cast<double>(top) - strength.pixels[i]) * duration));
}

void label_shapes(const ImageF& alpha, const Image<int32_t>* part, Image<int32_t>& label, int& count) {
	const int w = alpha.width, h = alpha.height;
	label = Image<int32_t>(w, h, -1);
	count = 0;
	std::vector<int> stack;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			if (label.at(x, y) >= 0 || !(alpha.at(x, y) >= 0.5f)) continue;
			label.at(x, y) = count;
			stack.assign(1, y * w + x);
			while (!stack.empty()) {
				const int i = stack.back(), cx = i % w, cy = i / w;
				stack.pop_back();
				for (int oy = -1; oy <= 1; oy++) {
					for (int ox = -1; ox <= 1; ox++) {
						const int nx = cx + ox, ny = cy + oy;
						if (!alpha.inside(nx, ny) || label.at(nx, ny) >= 0 || !(alpha.at(nx, ny) >= 0.5f)) continue;
						if (part && part->at(nx, ny) != part->at(cx, cy)) continue;
						label.at(nx, ny) = count;
						stack.push_back(ny * w + nx);
					}
				}
			}
			count++;
		}
	}
}

void edge_seeds(const ImageF& alpha, EdgeMode mode, double angle_deg, ImageF& initial, ImageF& strength, bool own_start,
				const Image<int32_t>* part) {
	const int w = alpha.width, h = alpha.height;
	initial = ImageF(w, h, kNever);
	strength = ImageF(w, h, 0.0f);
	auto solid = [&](int x, int y) { return alpha.inside(x, y) && alpha.at(x, y) >= 0.5f; };
	// (x, y) と同じ形の続きか
	auto joined = [&](int x, int y, int nx, int ny) { return solid(nx, ny) && (!part || part->at(nx, ny) == part->at(x, y)); };
	if (mode == EdgeMode::Outline) {
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				if (!solid(x, y)) continue;
				if (!joined(x, y, x - 1, y) || !joined(x, y, x + 1, y) || !joined(x, y, x, y - 1) || !joined(x, y, x, y + 1)) {
					initial.at(x, y) = 0.0f;
					strength.at(x, y) = 1.0f;
				}
			}
		}
		return;
	}
	// 一方向：形のかたまり（8近傍）ごとに、線が最初に触れる位置を探す
	const double rad = angle_deg * 3.14159265358979323846 / 180.0;
	const double dx = std::cos(rad), dy = std::sin(rad);
	auto proj = [&](int x, int y) { return (x + 0.5) * dx + (y + 0.5) * dy; };
	Image<int32_t> label;
	int count = 0;
	label_shapes(alpha, part, label, count);
	std::vector<double> comp_min(static_cast<size_t>(count), 1e30);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			if (label.at(x, y) >= 0) comp_min[static_cast<size_t>(label.at(x, y))] = std::min(comp_min[static_cast<size_t>(label.at(x, y))], proj(x, y));
	if (comp_min.empty()) return;
	const double g = *std::min_element(comp_min.begin(), comp_min.end());
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const int id = label.at(x, y);
			if (id < 0) continue;
			const double m = comp_min[static_cast<size_t>(id)];
			const double pj = proj(x, y);
			if (pj <= m + 1.0) {	// 最初に触れた所から1pxの帯。始まる t は線がそのピクセルに届いた距離
				initial.at(x, y) = static_cast<float>(pj - (own_start ? m : g));
				strength.at(x, y) = 1.0f;
			}
		}
	}
}

} // namespace af2
