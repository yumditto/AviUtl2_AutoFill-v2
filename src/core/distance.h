// ユークリッド距離変換（Felzenszwalb の方法、O(N)）とぼかし
#pragma once
#include "core/image.h"

namespace af2 {

// inside が true のピクセルから、いちばん近い false のピクセルまでの距離（px）。false のピクセルは0。
// false が1つもなければ、画像の外を false と見なす（端からの距離）
void distance_to_outside(const Image<uint8_t>& inside, ImageF& out);

// 各ピクセルから、いちばん近い「印のあるピクセル」までの距離（印のピクセルは0）。印が無ければ全部0
void distance_to_marked(const Image<uint8_t>& marked, ImageF& out);

// 各ピクセルから、いちばん近い「印のあるピクセル」の番号（y × 幅 + x）。印が無ければ全部 −1
void nearest_marked(const Image<uint8_t>& marked, Image<int32_t>& nearest);

// 箱ぼかしを3回（ガウスに近い）。radius は px（小数は丸める）
void blur(ImageF& img, double radius);

} // namespace af2
