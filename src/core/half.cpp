#include "core/half.h"

#include <algorithm>
#include <mutex>

#include "core/fmm.h"
#include "core/parallel.h"
#include "core/parts.h"

namespace af2 {

void pack_arrival(const ImageF& t, const ImageF& speed, PackedArrival& out, const ImageF* seed_strength, int threads,
				  const ImageF* visible, const Image<int32_t>* part) {
	const size_t n = t.pixels.size();
	const bool use_visible = visible && visible->pixels.size() == n;
	const int rows = t.height > 0 ? t.height : 1;
	const size_t row = n / static_cast<size_t>(rows);
	// 割る数：見える所の T の最大（分けて調べて、いちばん大きい物を取る）
	float t_max = 0.0f;
	std::mutex mutex;
	parallel_for(rows, threads, [&](int r0, int r1) {
		const size_t end = r1 == rows ? n : static_cast<size_t>(r1) * row;
		float m = 0.0f;
		for (size_t i = static_cast<size_t>(r0) * row; i < end; i++)
			if (t.pixels[i] != kNever && (!use_visible || visible->pixels[i] > 0.0f)) m = std::max(m, t.pixels[i]);
		std::lock_guard<std::mutex> lock(mutex);
		t_max = std::max(t_max, m);
	});
	out.scale = t_max > 1e-6f ? t_max : 1.0f;
	out.data.resize(n * 4);
	const double inv = 1.0 / out.scale;
	const bool has_speed = speed.pixels.size() == n, has_seed = seed_strength && seed_strength->pixels.size() == n;
	const bool has_part = part && part->pixels.size() == n;
	const uint16_t never = float_to_half(kNeverMark), one = float_to_half(1.0f);
	parallel_for(rows, threads, [&](int r0, int r1) {
		const size_t end = r1 == rows ? n : static_cast<size_t>(r1) * row;
		for (size_t i = static_cast<size_t>(r0) * row; i < end; i++) {
			uint16_t* p = &out.data[i * 4];
			const float v = t.pixels[i];
			if (v == kNever) {
				p[0] = never;
				p[1] = 0;
			} else {
				const double u = std::min(static_cast<double>(v) * inv, 1.0);
				const uint16_t hi = float_to_half(static_cast<float>(u));
				const double rest = u - static_cast<double>(half_to_float(hi));
				p[0] = hi;
				p[1] = float_to_half(static_cast<float>(rest * kLoScale));
			}
			// F と始点の強さは、ほとんどが 0 か 1 なので、変換を省く
			const float f = has_speed ? speed.pixels[i] : 0.0f;
			p[2] = f == 1.0f ? one : f == 0.0f ? uint16_t{ 0 } : float_to_half(f);
			if (has_part) {
				p[3] = part_to_half(part->pixels[i]);
				continue;
			}
			const float s = has_seed ? seed_strength->pixels[i] : 0.0f;
			p[3] = s > 0.0f ? float_to_half(1.0f + std::min(s, 1.0f)) : one;
		}
	});
}

float unpack_arrival_t(const PackedArrival& p, size_t pixel) {
	const float hi = half_to_float(p.data[pixel * 4 + 0]);
	if (hi > kNeverMark * 0.5f) return kNever;
	const float lo = half_to_float(p.data[pixel * 4 + 1]);
	return (hi + lo / kLoScale) * p.scale;
}

} // namespace af2
