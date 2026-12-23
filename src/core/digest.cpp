#include "core/digest.h"

#include <algorithm>

#include "core/half.h"

namespace af2 {

namespace {

uint32_t level(uint16_t half) {
	const float v = half_to_float(half);
	return v > 0.0f ? static_cast<uint32_t>(std::min(v, 1.0f) * 255.0f + 0.5f) : 0u;  // NaN は0
}

} // namespace

void digest_image(const uint16_t* image, int width, int height, bool color, std::vector<uint16_t>& out) {
	const int dw = digest_size(width), dh = digest_size(height);
	out.resize(static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4);
	uint16_t* o = out.data();
	for (int by = 0; by < dh; by++) {
		for (int bx = 0; bx < dw; bx++) {
			uint32_t h1 = 2166136261u, h2 = 2654435769u;
			for (int y = by * kDigestBlock; y < std::min((by + 1) * kDigestBlock, height); y++) {
				for (int x = bx * kDigestBlock; x < std::min((bx + 1) * kDigestBlock, width); x++) {
					const uint16_t* p = image + (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
					uint32_t value = level(p[3]);
					h1 = (h1 ^ value) * 16777619u;
					if (color) value += level(p[0]) * 256u + level(p[1]) * 65536u + level(p[2]) * 16777216u;
					h2 = (h2 ^ value) * 2246822519u;
					h2 ^= h2 >> 13;
				}
			}
			h1 ^= h1 >> 15;
			h2 ^= h2 >> 16;
			for (const uint32_t v : { h1 & 2047u, (h1 >> 11) & 2047u, h2 & 2047u, (h2 >> 11) & 2047u }) *o++ = float_to_half(static_cast<float>(v));
		}
	}
}

} // namespace af2
