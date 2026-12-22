#include "core/arrival.h"

#include "core/distance.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace af2 {

void speed_from_alpha(const ImageF& alpha, double border_strength, ImageF& speed) {
	const float k = static_cast<float>(1.0 - std::clamp(border_strength, 0.0, 1.0));
	speed = ImageF(alpha.width, alpha.height, 0.0f);
	for (size_t i = 0; i < alpha.pixels.size(); i++) {
		// ごく小さい値は0にする。橋の縁のアンチエイリアスで 2e-16 のような値が出ると、そこの T が 1e15 になり、
		// GPU に渡すときの割る数（T の最大）が大きくなりすぎて、全部の T が0になる（実機：2フレーム目で全体が出た）
		const float raw = std::clamp(alpha.pixels[i], 0.0f, 1.0f);
		const float a = raw < kMinCover ? 0.0f : raw;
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

ImageF line_walls(const ImageF& alpha, const ImageF& luma, bool dark, double threshold) {
	ImageF wall(alpha.width, alpha.height, 0.0f);
	const float th = static_cast<float>(threshold);
	for (size_t i = 0; i < alpha.pixels.size(); i++) {
		if (alpha.pixels[i] < 0.5f) continue;
		const float l = luma.pixels[i];
		wall.pixels[i] = (dark ? l < th : l > th) ? 1.0f : 0.0f;
	}
	return wall;
}

void fill_walls(const ImageF& alpha, const ImageF& wall, ImageF& t) {
	// 線のピクセルは、いちばん近い「線でない形のピクセル」と同じ所に属する（線の両側で半分ずつ）。
	// そのピクセルが塗られたら、距離の分だけ遅れて埋まる（線に沿って先へ伸びていかない）
	Image<uint8_t> mark(t.width, t.height, 0);
	bool any_wall = false;
	for (size_t i = 0; i < t.pixels.size(); i++) {
		const bool w = wall.pixels[i] >= 0.5f;
		if (!w && alpha.pixels[i] >= 0.5f) mark.pixels[i] = 1;
		if (w && alpha.pixels[i] > 0.0f) any_wall = true;
	}
	if (!any_wall) return;
	Image<int32_t> nearest;
	nearest_marked(mark, nearest);
	constexpr int kNear = 3;
	for (int y = 0; y < t.height; y++) {
		for (int x = 0; x < t.width; x++) {
			const size_t i = t.index(x, y);
			if (wall.pixels[i] < 0.5f || alpha.pixels[i] <= 0.0f) continue;
			float best = t.pixels[i];
			const int32_t j = nearest.pixels[i];
			if (j >= 0 && t.pixels[static_cast<size_t>(j)] != kNever) {
				const int jx = j % t.width, jy = j / t.width;
				best = std::min(best, t.pixels[static_cast<size_t>(j)] + static_cast<float>(std::hypot(x - jx, y - jy)));
			}
			// 細い線の真ん中は両側から同じ距離なので、近く（3px）の塗られた側からも取る（片側だけ塗られても線が欠けない）
			for (int oy = -kNear; oy <= kNear; oy++) {
				for (int ox = -kNear; ox <= kNear; ox++) {
					const int nx = x + ox, ny = y + oy;
					if (!t.inside(nx, ny) || mark.at(nx, ny) == 0) continue;
					const float tv = t.at(nx, ny);
					if (tv != kNever) best = std::min(best, tv + static_cast<float>(std::hypot(ox, oy)));
				}
			}
			t.pixels[i] = best;
		}
	}
}

float visible_t_min(const ImageF& alpha, const ImageF& t) {
	float m = kNever;
	for (size_t i = 0; i < t.pixels.size() && i < alpha.pixels.size(); i++) {
		if (alpha.pixels[i] > 0.0f && t.pixels[i] != kNever) m = std::min(m, t.pixels[i]);
	}
	return m == kNever ? 0.0f : m;
}

} // namespace af2
