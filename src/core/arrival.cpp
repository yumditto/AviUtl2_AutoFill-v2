#include "core/arrival.h"

#include "core/distance.h"
#include "core/parallel.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>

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

void fill_walls(const ImageF& alpha, const ImageF& wall, ImageF& t, const Image<int32_t>* part, ImageF* speed) {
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
					if (part && part->at(nx, ny) != part->pixels[i]) continue;
					const float tv = t.at(nx, ny);
					if (tv != kNever) best = std::min(best, tv + static_cast<float>(std::hypot(ox, oy)));
				}
			}
			// T を距離で入れたので、F は1（境界の F はほぼ0。そのままだと、先端が過ぎても線が長い間うすいままになる）
			if (speed && best < t.pixels[i]) speed->pixels[i] = 1.0f;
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

VisibleRange visible_range(const ImageF& alpha, const ImageF& t, const ImageF& speed, int threads) {
	const size_t n = std::min({ t.pixels.size(), alpha.pixels.size(), speed.pixels.size() });
	const size_t w = static_cast<size_t>(std::max(t.width, 0));
	float t_min = kNever, t_max = 0.0f, f_min = 1.0f;
	bool all = true, any = false;
	VisibleRange r;
	std::mutex mutex;
	parallel_for(t.height, threads, [&](int y0, int y1) {
		FrontRange front;
		float lo = kNever, hi = 0.0f, f = 1.0f;
		bool ok = true, seen = false;
		const size_t end = std::min(n, static_cast<size_t>(y1) * w);
		for (size_t i = static_cast<size_t>(y0) * w; i < end; i++) {
			if (!(alpha.pixels[i] > 0.0f)) continue;
			seen = true;
			const float v = t.pixels[i];
			if (v == kNever) {
				ok = false;
				continue;
			}
			lo = std::min(lo, v);
			hi = std::max(hi, v);
			f = std::min(f, speed.pixels[i]);
			front.add(v, speed.pixels[i], alpha.pixels[i]);
		}
		std::lock_guard<std::mutex> lock(mutex);
		t_min = std::min(t_min, lo);
		t_max = std::max(t_max, hi);
		f_min = std::min(f_min, f);
		all = all && ok;
		any = any || seen;
		r.front.add(front);
	});
	r.t_min = t_min == kNever ? 0.0f : t_min;
	r.t_max = t_max;
	r.f_min = f_min;
	r.all_reached = any && all;
	return r;
}

void settle_faint(const ImageF& alpha, const ImageF& speed, ImageF& t, ImageF& out_speed, bool islands, double max_distance,
				  const Image<int32_t>* part, int threads, std::vector<std::pair<size_t, int32_t>>* moved) {
	const int w = t.width, h = t.height;
	constexpr int kEdge = 2;
	constexpr float kHaze = 1.0f / 32.0f;	// これより薄い所は、ほとんど見えない
	constexpr double kHazeEdge = 4.0;
	struct Fix {
		size_t i;
		float t, f;
	};
	std::vector<Fix> fixes;
	std::vector<size_t> alone;	// 届かない薄いピクセル
	std::vector<size_t> haze;	// ほとんど見えないピクセル
	std::mutex mutex;
	auto solid = [&](size_t j) { return alpha.pixels[j] >= 0.5f && t.pixels[j] != kNever; };
	parallel_for(h, threads, [&](int y0, int y1) {
		std::vector<Fix> mine;
		std::vector<size_t> left, dim;
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = t.index(x, y);
				const float a = alpha.pixels[i];
				if (!(a > 0.0f) || a >= 0.5f) continue;
				float best = t.pixels[i], f = 0.0f;
				for (int oy = -kEdge; oy <= kEdge; oy++) {
					for (int ox = -kEdge; ox <= kEdge; ox++) {
						const int d2 = ox * ox + oy * oy;
						if (d2 > kEdge * kEdge || !t.inside(x + ox, y + oy)) continue;
						const size_t j = t.index(x + ox, y + oy);
						if (!solid(j) || (part && part->pixels[j] != part->pixels[i])) continue;
						const float v = t.pixels[j] + std::sqrt(static_cast<float>(d2));
						if (v < best) {
							best = v;
							f = speed.pixels[j];
						}
					}
				}
				if (f > 0.0f) mine.push_back(Fix{ i, best, f });
				else if (a < kHaze) dim.push_back(i);
				else if (t.pixels[i] == kNever) left.push_back(i);
			}
		}
		std::lock_guard<std::mutex> lock(mutex);
		fixes.insert(fixes.end(), mine.begin(), mine.end());
		alone.insert(alone.end(), left.begin(), left.end());
		haze.insert(haze.end(), dim.begin(), dim.end());
	});
	auto apply = [&] {
		if (fixes.empty()) return;
		if (out_speed.empty()) out_speed = speed;
		for (const Fix& x : fixes) {
			t.pixels[x.i] = x.t;
			out_speed.pixels[x.i] = x.f;
		}
		fixes.clear();
	};
	// ref のうち、いちばん近い所の T + 距離にする（前より早くなるときだけ）。limit(i)：直してよい距離（0 = 直さない）
	auto follow = [&](const std::vector<size_t>& list, auto&& ref, auto&& limit) {
		if (list.empty()) return;
		Image<uint8_t> mark(w, h, 0);
		for (size_t i = 0; i < mark.pixels.size(); i++) mark.pixels[i] = ref(i) ? 1 : 0;
		Image<int32_t> nearest;
		nearest_marked(mark, nearest, threads);
		const ImageF& f = out_speed.empty() ? speed : out_speed;
		for (size_t i : list) {
			const int32_t j = nearest.pixels[i];
			if (j < 0) continue;
			const bool other = part && part->pixels[static_cast<size_t>(j)] != part->pixels[i];
			// 別のかたまりの方が近いときは、どこからも届いていない所だけ、そのかたまりに入れる
			if (other && (!moved || t.pixels[i] != kNever)) continue;
			const double dx = static_cast<double>(i % w) - j % w, dy = static_cast<double>(i / w) - j / w;
			const double d = std::sqrt(dx * dx + dy * dy);
			const float v = t.pixels[static_cast<size_t>(j)] + static_cast<float>(d);
			if (!(d <= limit(i) && v < t.pixels[i])) continue;
			fixes.push_back(Fix{ i, v, f.pixels[static_cast<size_t>(j)] });
			if (other) moved->emplace_back(i, part->pixels[static_cast<size_t>(j)]);
		}
	};
	const double inf = std::numeric_limits<double>::infinity();
	const double far_limit = !islands ? 0.0 : max_distance > 0.0 ? max_distance : inf;
	out_speed = ImageF();
	apply();
	follow(alone, solid, [&](size_t) { return far_limit; });
	apply();
	follow(haze, [&](size_t j) { return alpha.pixels[j] >= kHaze && t.pixels[j] != kNever; },
		   [&](size_t i) { return t.pixels[i] != kNever ? inf : std::max(far_limit, kHazeEdge); });
	apply();
}

std::vector<VisibleRange> part_visible_ranges(const ImageF& alpha, const ImageF& t, const ImageF& speed, const Image<int32_t>& part, int count) {
	std::vector<VisibleRange> out(static_cast<size_t>(std::max(count, 0)));
	std::vector<uint8_t> state(out.size(), 0);	// 1 = 見える所がある、2 = 届いた所がある、4 = 届かない所がある
	for (size_t i = 0; i < t.pixels.size(); i++) {
		if (!(alpha.pixels[i] > 0.0f)) continue;
		const size_t p = static_cast<size_t>(part.pixels[i]);
		const float v = t.pixels[i];
		if (v == kNever) {
			state[p] |= 1 | 4;
			continue;
		}
		VisibleRange& r = out[p];
		r.t_min = state[p] & 2 ? std::min(r.t_min, v) : v;
		r.t_max = std::max(r.t_max, v);
		r.f_min = std::min(r.f_min, speed.pixels[i]);
		r.front.add(v, speed.pixels[i], alpha.pixels[i]);
		state[p] |= 1 | 2;
	}
	for (size_t p = 0; p < out.size(); p++) out[p].all_reached = state[p] == 3;
	return out;
}

} // namespace af2
