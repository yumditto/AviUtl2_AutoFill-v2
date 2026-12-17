// 32bit float を RGBA8 の4バイトに詰める・戻す（構成案6章の案A）
// バイト順：r = 最下位バイト ... a = 最上位バイト（リトルエンディアンのまま）
// シェーダー側は Load した値を round(v * 255) でバイトに戻し、asfloat で復元する
#pragma once
#include <cstdint>
#include <cstring>

#include "image.h"

namespace af2 {

inline Rgba8 pack_float(float value) {
	uint32_t bits;
	std::memcpy(&bits, &value, sizeof(bits));
	return Rgba8{ static_cast<uint8_t>(bits & 0xff), static_cast<uint8_t>((bits >> 8) & 0xff),
				  static_cast<uint8_t>((bits >> 16) & 0xff), static_cast<uint8_t>((bits >> 24) & 0xff) };
}

inline float unpack_float(Rgba8 p) {
	uint32_t bits = static_cast<uint32_t>(p.r) | (static_cast<uint32_t>(p.g) << 8) | (static_cast<uint32_t>(p.b) << 16) |
					(static_cast<uint32_t>(p.a) << 24);
	float value;
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

} // namespace af2
