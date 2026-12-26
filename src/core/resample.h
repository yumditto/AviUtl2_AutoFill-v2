// 計算解像度（1/2・2倍）のための拡大縮小（S8）
#pragma once
#include "core/image.h"

namespace af2 {

// 縮小は面積の平均、拡大は直線補間（ピクセルの中心で合わせる）
ImageF resize_image(const ImageF& src, int width, int height, int threads = 1);

// T の拡大縮小。届かない所（kNever）は混ぜず、まわりが全部届かなければ kNever。値に factor を掛ける
// from・to：かたまりの番号（t と出力の大きさ）。渡すと、番号の違う所の T を混ぜない（色ごと。S16）
ImageF resize_arrival(const ImageF& t, int width, int height, float factor, int threads = 1, const Image<int32_t>* from = nullptr,
					  const Image<int32_t>* to = nullptr);

// from を to の大きさに直したときに消えた小さい点（1〜2px）を戻す（消えたままだと、そこは最後まで塗られない）
void keep_specks(const ImageF& from, ImageF& to, int threads = 1);

// 計算解像度の大きさ（1以上）
inline int scaled_size(int n, double scale) {
	const double v = n * scale;
	return v < 1.0 ? 1 : static_cast<int>(v + 0.5);
}

} // namespace af2
