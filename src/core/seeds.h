// 始点 → T の初期値（docs/01_構成案.md 3.1 の5）
//   ノイズ：T₀ = t((1 − n) × 持続時間)。明るい所ほど早く始まる
//   レイヤー：値（アルファか輝度）が0.5以上の所が T₀ = 0
// どちらも、始点の強さ（0〜1）を確認表示用に返す
#pragma once
#include <cstdint>
#include <functional>

#include "core/image.h"

namespace af2 {

struct NoiseSeedParams {
	double duration = 2.0;	  // 秒
	int complexity = 4;		  // 重ねる数
	double evolution = 0.0;	  // 度。360度で模様1つ分動く
	double scale = 200.0;	  // px
	double offset_x = 0.0;	  // オブジェクト座標
	double offset_y = 0.0;
	double contrast = 100.0;  // %
	uint32_t seed = 0;
};

// 画像の中心を(0,0)とするオブジェクト座標でノイズを読む
void noise_seeds(int width, int height, const NoiseSeedParams& p, const std::function<double(double)>& sec_to_t, ImageF& initial,
				 ImageF& strength);

// value：別レイヤーの値（0〜1）。中心を合わせて等倍で置く（決定事項）
void layer_seeds(int width, int height, const ImageF& value, ImageF& initial, ImageF& strength);

} // namespace af2
