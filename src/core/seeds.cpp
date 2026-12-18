#include "core/seeds.h"

#include "core/fmm.h"
#include "core/noise.h"

namespace af2 {

void noise_seeds(int width, int height, const NoiseSeedParams& p, const std::function<double(double)>& sec_to_t, ImageF& initial,
				 ImageF& strength) {
	initial = ImageF(width, height, kNever);
	strength = ImageF(width, height, 0.0f);
	const FractalNoise noise(p.seed);
	const double inv = 1.0 / (p.scale > 1e-3 ? p.scale : 1e-3);
	const double z = p.evolution / 360.0;
	for (int j = 0; j < height; j++) {
		const double oy = j + 0.5 - height * 0.5 - p.offset_y;
		for (int i = 0; i < width; i++) {
			const double ox = i + 0.5 - width * 0.5 - p.offset_x;
			const double n = noise.value01(ox * inv, oy * inv, z, p.complexity, p.contrast);
			initial.at(i, j) = static_cast<float>(sec_to_t((1.0 - n) * p.duration));
			strength.at(i, j) = static_cast<float>(n);
		}
	}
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

} // namespace af2
