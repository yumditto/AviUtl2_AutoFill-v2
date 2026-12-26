// 別のレイヤーの置き方（S15。S17 で src/plugin/layers から移した）
#pragma once
#include "core/image.h"

namespace af2 {

// この画像の px（中心から）→ レイヤーの画像の px（中心から）：(m0 m1; m2 m3) × 位置 ＋ (x, y)
struct Placement {
	bool on = false;  // false なら中心を合わせて等倍
	double m[4] = { 1, 0, 0, 1 };
	double x = 0.0, y = 0.0;
};
// 1ピクセルを縦横いくつに分けて読むか（相手を縮めて置くとき。1〜4）
int placement_samples(const Placement& p);
// value を、place に合わせて w×h に置き直す（シェーダーの place_ps と同じ計算）。outside：レイヤーの画像の外の値
// res：w×h が、この画像の何倍か（計算解像度）
ImageF place_value(const ImageF& value, const Placement& place, int w, int h, float outside, int threads, double res = 1.0);

} // namespace af2
