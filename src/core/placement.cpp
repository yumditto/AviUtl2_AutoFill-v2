#include "core/placement.h"

#include <algorithm>
#include <cmath>

#include "core/parallel.h"

namespace af2 {

int placement_samples(const Placement& p) {
	const double scale = std::max(std::hypot(p.m[0], p.m[2]), std::hypot(p.m[1], p.m[3]));
	return std::clamp(static_cast<int>(std::ceil(scale - 0.05)), 1, 4);
}

ImageF place_value(const ImageF& value, const Placement& p, int w, int h, float outside, int threads, double res) {
	ImageF out(w, h, 0.0f);
	const int n = placement_samples(p);
	const double cx = w * 0.5, cy = h * 0.5, lx = value.width * 0.5 + p.x, ly = value.height * 0.5 + p.y;
	auto read = [&](int x, int y) { return value.inside(x, y) ? value.at(x, y) : outside; };
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				float sum = 0.0f;
				for (int j = 0; j < n; j++) {
					for (int i = 0; i < n; i++) {
						const double px = (x + (i + 0.5) / n - cx) / res, py = (y + (j + 0.5) / n - cy) / res;
						const double sx = p.m[0] * px + p.m[1] * py + lx - 0.5, sy = p.m[2] * px + p.m[3] * py + ly - 0.5;
						const int ax = static_cast<int>(std::floor(sx + 1e-3)), ay = static_cast<int>(std::floor(sy + 1e-3));
						float fx = static_cast<float>(std::clamp(sx - ax, 0.0, 1.0)), fy = static_cast<float>(std::clamp(sy - ay, 0.0, 1.0));
						if (fx < 2e-3f) fx = 0.0f;
						if (fy < 2e-3f) fy = 0.0f;
						const float top = read(ax, ay) + (read(ax + 1, ay) - read(ax, ay)) * fx;
						const float bottom = read(ax, ay + 1) + (read(ax + 1, ay + 1) - read(ax, ay + 1)) * fx;
						sum += top + (bottom - top) * fy;
					}
				}
				out.at(x, y) = sum / static_cast<float>(n * n);
			}
		}
	});
	return out;
}

} // namespace af2
