#include "core/half.h"

#include <algorithm>

#include "core/fmm.h"
#include "core/parallel.h"

namespace af2 {

void pack_arrival(const ImageF& t, const ImageF& speed, PackedArrival& out, const ImageF* seed_strength, int threads,
				  const ImageF* visible) {
	const size_t n = t.pixels.size();
	float t_max = 0.0f;
	const bool use_visible = visible && visible->pixels.size() == n;
	for (size_t i = 0; i < n; i++)
		if (t.pixels[i] != kNever && (!use_visible || visible->pixels[i] > 0.0f)) t_max = std::max(t_max, t.pixels[i]);
	out.scale = t_max > 1e-6f ? t_max : 1.0f;
	out.data.resize(n * 4);
	const double inv = 1.0 / out.scale;
	const int rows = t.height > 0 ? t.height : 1;
	const size_t row = rows > 0 ? n / static_cast<size_t>(rows) : n;
	parallel_for(rows, threads, [&](int r0, int r1) {
		const size_t end = r1 == rows ? n : static_cast<size_t>(r1) * row;
		for (size_t i = static_cast<size_t>(r0) * row; i < end; i++) {
			uint16_t* p = &out.data[i * 4];
			const float v = t.pixels[i];
			if (v == kNever) {
				p[0] = float_to_half(kNeverMark);
				p[1] = 0;
			} else {
				const double u = std::min(static_cast<double>(v) * inv, 1.0);
				const uint16_t hi = float_to_half(static_cast<float>(u));
				const double rest = u - static_cast<double>(half_to_float(hi));
				p[0] = hi;
				p[1] = float_to_half(static_cast<float>(rest * kLoScale));
			}
			p[2] = float_to_half(i < speed.pixels.size() ? speed.pixels[i] : 0.0f);
			const float s = seed_strength && i < seed_strength->pixels.size() ? seed_strength->pixels[i] : 0.0f;
			p[3] = float_to_half(1.0f + std::clamp(s, 0.0f, 1.0f));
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
