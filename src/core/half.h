// 16bit浮動小数（GPUの R16G16B16A16_FLOAT）との変換と、T を2つの16bitに分けて渡す詰め方
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

#include "core/image.h"

namespace af2 {

// float → half（最近接偶数に丸める。範囲外は無限大、NaNはNaN）
inline uint16_t float_to_half(float value) {
	uint32_t f;
	std::memcpy(&f, &value, 4);
	const uint32_t sign = (f >> 16) & 0x8000u;
	const uint32_t exp = (f >> 23) & 0xffu;
	uint32_t mant = f & 0x7fffffu;
	if (exp == 0xffu) return static_cast<uint16_t>(sign | 0x7c00u | (mant ? 0x200u : 0u));
	int e = static_cast<int>(exp) - 127 + 15;
	if (e >= 31) return static_cast<uint16_t>(sign | 0x7c00u);
	if (e <= 0) {
		if (e < -10) return static_cast<uint16_t>(sign);
		mant |= 0x800000u;
		const int shift = 14 - e;
		uint32_t h = mant >> shift;
		const uint32_t rem = mant & ((1u << shift) - 1u);
		const uint32_t half = 1u << (shift - 1);
		if (rem > half || (rem == half && (h & 1u))) h++;
		return static_cast<uint16_t>(sign | h);
	}
	uint32_t h = (static_cast<uint32_t>(e) << 10) | (mant >> 13);
	const uint32_t rem = mant & 0x1fffu;
	if (rem > 0x1000u || (rem == 0x1000u && (h & 1u))) h++;	 // 繰り上がりで指数も上がる
	return static_cast<uint16_t>(sign | h);
}

inline float half_to_float(uint16_t h) {
	const uint32_t sign = (static_cast<uint32_t>(h) & 0x8000u) << 16;
	const uint32_t exp = (h >> 10) & 0x1fu;
	uint32_t mant = h & 0x3ffu;
	uint32_t f;
	if (exp == 0) {
		if (mant == 0) {
			f = sign;
		} else {
			int e = -1;
			do {
				e++;
				mant <<= 1;
			} while ((mant & 0x400u) == 0);
			f = sign | (static_cast<uint32_t>(127 - 15 - e) << 23) | ((mant & 0x3ffu) << 13);
		}
	} else if (exp == 31) {
		f = sign | 0x7f800000u | (mant << 13);
	} else {
		f = sign | ((exp + 127 - 15) << 23) | (mant << 13);
	}
	float out;
	std::memcpy(&out, &f, 4);
	return out;
}

// T と F を GPU に渡す形（1ピクセル = 16bit × 4）
//   R = hi、G = lo × kLoScale、B = F、A = 1 + 始点の強さ（0〜1。確認表示用）か、かたまりの番号（src/core/parts.h）
//   T = (hi + G / kLoScale) × scale。届かない所は R = kNeverMark
// HF64 で送ると乗算済みへの変換はない（実機、docs/05 #17）
constexpr float kLoScale = 2048.0f;
constexpr float kNeverMark = 4.0f;

struct PackedArrival {
	std::vector<uint16_t> data;	 // width × height × 4
	float scale = 1.0f;			 // T を 0〜1 に直すときの割る数
};

// 0〜1 に直した T を、hi と lo × kLoScale に分ける
inline void pack_t(double u, uint16_t* p) {
	u = std::min(u, 1.0);
	p[0] = float_to_half(static_cast<float>(u));
	p[1] = float_to_half(static_cast<float>((u - static_cast<double>(half_to_float(p[0]))) * kLoScale));
}

// threads：並列に使うスレッドの数（結果は同じ）
// visible：見える所（A > 0）。あれば割る数をその中の T の最大にする（見えない橋の T が大きくても精度が落ちない）。
//          見えない所の、それより大きい T は、最大の値に丸める
// part：かたまりの番号（src/core/parts.h）。あれば A に始点の強さの代わりに入れる
void pack_arrival(const ImageF& t, const ImageF& speed, PackedArrival& out, const ImageF* seed_strength = nullptr, int threads = 1,
				  const ImageF* visible = nullptr, const Image<int32_t>* part = nullptr);
// 1ピクセルを戻す（テスト用。シェーダーと同じ計算）
float unpack_arrival_t(const PackedArrival& p, size_t pixel);

} // namespace af2
