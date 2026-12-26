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

// 画像の中心を(0,0)とするオブジェクト座標でノイズを読む。T₀ = t((いちばん高い値 − 値) × 持続時間)
// いちばん高い値は、形の中（alpha ≧ 0.5）で探す。形の中のどこかが0秒なので、始まるまで待たない
// threads：並列に使うスレッドの数（結果は同じ。sec_to_t は同時に呼ばれる）
void noise_seeds(const ImageF& alpha, const NoiseSeedParams& p, const std::function<double(double)>& sec_to_t, ImageF& initial,
				 ImageF& strength, int threads = 1);

// value：別レイヤーの値（0〜1）。中心を合わせて等倍で置く（決定事項）
void layer_seeds(int width, int height, const ImageF& value, ImageF& initial, ImageF& strength);

// 明るさ始点（S9）：value（0〜1、元画像の明るさや色）が高い所ほど早く始まる。T₀ = t((いちばん高い v' − v') × 持続時間)
// v' = コントラストを掛けた値（invert なら 1 − v を使う）。始点の強さは v'。
// alpha ≧ 0.5 の所だけを使う。いちばん高い所が0秒なので、暗い画像でも始まるまで待たない
void value_seeds(const ImageF& value, const ImageF& alpha, double duration, double contrast_percent, bool invert,
				 const std::function<double(double)>& sec_to_t, ImageF& initial, ImageF& strength);

// 形（alpha ≧ 0.5）のつながり（8近傍）ごとに番号をつける。形でない所は −1。part：番号の違う所は、つながっていないと見なす
void label_shapes(const ImageF& alpha, const Image<int32_t>* part, Image<int32_t>& label, int& count);

// 辺始点（S9）。alpha は通れる所（A ≧ 0.5 を形とする）
//   一方向：angle_deg の向き（0 = 左から右、90 = 上から下）に進む線が、形のかたまりごとに最初に触れた所から始まる。
//           かたまりの始まる t = 線がそこまで進んだ距離（px。速さ1で、その後の広がりと同じ速さ）
//   外周：形の縁（透明な所や画像の端と接するピクセル）から同時に始まる
enum class EdgeMode { Direction = 0, Outline = 1 };
// own_start：かたまりごとに、線が最初に触れた時を0にする（かたまりごとの遅延。S12）
// part：番号の違う所は、別の形と見なす（色ごと。S16）
void edge_seeds(const ImageF& alpha, EdgeMode mode, double angle_deg, ImageF& initial, ImageF& strength, bool own_start = false,
				const Image<int32_t>* part = nullptr);

} // namespace af2
