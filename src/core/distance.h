// ユークリッド距離変換（Felzenszwalb の方法、O(N)）とぼかし
#pragma once
#include "core/image.h"

namespace af2 {

// inside が true のピクセルから、いちばん近い false のピクセルまでの距離（px）。false のピクセルは0。
// false が1つもなければ、画像の外を false と見なす（端からの距離）
void distance_to_outside(const Image<uint8_t>& inside, ImageF& out, int threads = 1);

// 各ピクセルから、いちばん近い「印のあるピクセル」までの距離（印のピクセルは0）。印が無ければ全部0
void distance_to_marked(const Image<uint8_t>& marked, ImageF& out, int threads = 1);

// 各ピクセルから、いちばん近い「印のあるピクセル」の番号（y × 幅 + x）。印が無ければ全部 −1
void nearest_marked(const Image<uint8_t>& marked, Image<int32_t>& nearest, int threads = 1);

// 形（A ≧ 0.5）からの符号つき距離と、外のピクセルからいちばん近い形のピクセルへのずれ（塗りの拡大縮小に使う）
//   dist：外は形までの距離（> 0）、中は −（外までの距離）。形が無ければ全部 kNoShape
//   dx, dy：外のピクセルから近い形のピクセルへのずれ。中は0
constexpr float kNoShape = 10000.0f;
// threads：並列に使うスレッドの数
void shape_geometry(const ImageF& alpha, ImageF& dist, Image<int16_t>& dx, Image<int16_t>& dy, int threads = 1);

// 中のピクセルから縁までの距離を、縁のピクセルの A でなめらかにする補正（S12。水彩の縁と液体のつやに使う）
//   補正した距離 = −dist + soft。soft は −1〜0、外のピクセルは0。
//   dist は px 単位の段になるので、斜めの縁に光を当てると、はしごのような模様が出る。それを消す
void smooth_edge_offset(const ImageF& alpha, ImageF& soft, int threads = 1);

// 箱ぼかしを3回（ガウスに近い）。radius は px（小数は丸める）
void blur(ImageF& img, double radius, int threads = 1);

} // namespace af2
