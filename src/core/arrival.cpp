#include "core/arrival.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace af2 {

void speed_from_alpha(const ImageF& alpha, double border_strength, ImageF& speed) {
	const float k = static_cast<float>(1.0 - std::clamp(border_strength, 0.0, 1.0));
	speed = ImageF(alpha.width, alpha.height, 0.0f);
	for (size_t i = 0; i < alpha.pixels.size(); i++) {
		const float a = std::clamp(alpha.pixels[i], 0.0f, 1.0f);
		speed.pixels[i] = a + (1.0f - a) * k;
	}
}

bool snap_to_opaque(const ImageF& alpha, double& x, double& y) {
	if (alpha.empty()) return false;
	const int px = static_cast<int>(std::floor(x));
	const int py = static_cast<int>(std::floor(y));
	if (alpha.inside(px, py) && alpha.at(px, py) >= 0.5f) return false;
	for (float threshold : { 0.5f, 1e-6f }) {
		double best = std::numeric_limits<double>::infinity();
		int bx = -1, by = -1;
		for (int j = 0; j < alpha.height; j++) {
			for (int i = 0; i < alpha.width; i++) {
				if (alpha.at(i, j) < threshold) continue;
				const double dx = i + 0.5 - x, dy = j + 0.5 - y;
				const double d = dx * dx + dy * dy;
				if (d < best) {
					best = d;
					bx = i;
					by = j;
				}
			}
		}
		if (bx >= 0) {
			x = bx + 0.5;
			y = by + 0.5;
			return true;
		}
	}
	return false;
}

float visible_t_max(const ImageF& alpha, const ImageF& t) {
	float m = 0.0f;
	for (size_t i = 0; i < t.pixels.size() && i < alpha.pixels.size(); i++) {
		if (alpha.pixels[i] > 0.0f && t.pixels[i] != kNever) m = std::max(m, t.pixels[i]);
	}
	return m;
}

void extend_outside(const ImageF& alpha, const ImageF& t, ImageF& out, const ImageF* dist, float limit) {
	// 形の中（A ≧ 0.5）の T を確定として、速さ1で外へ広げる。dist があれば、形からの距離が limit までの所だけ
	ImageF speed(t.width, t.height, 1.0f), known(t.width, t.height, kNever);
	for (size_t i = 0; i < t.pixels.size(); i++) {
		if (alpha.pixels[i] >= 0.5f && t.pixels[i] != kNever) known.pixels[i] = t.pixels[i];
		if (dist && dist->pixels[i] > limit) speed.pixels[i] = 0.0f;
	}
	fast_marching_from(speed, known, out);
	for (size_t i = 0; i < t.pixels.size(); i++)
		if (alpha.pixels[i] >= 0.5f) out.pixels[i] = t.pixels[i];
}

float visible_t_min(const ImageF& alpha, const ImageF& t) {
	float m = kNever;
	for (size_t i = 0; i < t.pixels.size() && i < alpha.pixels.size(); i++) {
		if (alpha.pixels[i] > 0.0f && t.pixels[i] != kNever) m = std::min(m, t.pixels[i]);
	}
	return m == kNever ? 0.0f : m;
}

} // namespace af2
