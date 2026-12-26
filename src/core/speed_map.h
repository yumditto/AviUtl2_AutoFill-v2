// 速度マップ（docs/01_構成案.md 3.3）。白いほど速く、黒いほど遅い（0〜1）
// オンにした種類を掛け合わせ、S = exp(−k ×（1 − m））、k = 1.5 × 影響度/100 で F に掛ける
#pragma once
#include <cstdint>

#include "core/image.h"
#include "core/seeds.h"

namespace af2 {

struct BorderSlowParams {
	double blur = 10.0;	  // px
	double erode = 2.0;	  // px
};

enum class Outline { Alpha = 0, Edges = 1 };

struct FlowParams {
	Outline outline = Outline::Alpha;
	double threshold = 0.5;	  // 0〜1
	double smoothness = 2.0;  // px（エッジ検出のときだけ）
	int lines = 4;
	double line_width = 0.4;  // 0〜1
	double inset = 1.0;		  // px
	double softness = 0.5;	  // 0〜1
	bool invert = false;
};

struct TurbulenceParams {
	int complexity = 3;
	double evolution = 0.0;	   // 度
	double scale = 100.0;	   // px
	double brightness = 0.0;   // −1〜1
	double contrast = 100.0;   // %
	uint32_t seed = 0;
};

// 境界で減速：A を侵食してからぼかした物
void border_slow_map(const ImageF& alpha, const BorderSlowParams& p, ImageF& out, int threads = 1);
// 形に沿う流れ：輪郭からの深さの上に筋を置く。luma はエッジ検出のときに使う（0〜1）
void flow_map(const ImageF& alpha, const ImageF& luma, const FlowParams& p, ImageF& out, int threads = 1);
// 上の2つの、距離の計算と、そこから先（移動を付けて何枚も作るとき、距離は使い回す。S17）
struct FlowShape {
	Image<uint8_t> region;
	ImageF depth, thick;  // 輪郭からの深さと、その形のいちばん深い所
};
void border_slow_from(const ImageF& depth, const BorderSlowParams& p, ImageF& out, int threads = 1);
void shape_depth(const ImageF& alpha, ImageF& depth, int threads = 1);
void flow_shape(const ImageF& alpha, const ImageF& luma, const FlowParams& p, FlowShape& out, int threads = 1);
void flow_from(const FlowShape& shape, const FlowParams& p, ImageF& out);
// 乱流ノイズ（オブジェクト座標、画像の中心が0）
void turbulence_map(int width, int height, const TurbulenceParams& p, ImageF& out, int threads = 1);
// 乱流ノイズを、step px ごとの格子で読む（動く速度マップ用。S15）。格子の (i, j) は (i × step − cx, j × step − cy) の値
void turbulence_grid(int width, int height, double step, double cx, double cy, const TurbulenceParams& p, ImageF& out, int threads = 1);
// 別レイヤーの値（中心を合わせて等倍。外は1 = 影響なし）
void layer_map(int width, int height, const ImageF& value, ImageF& out);

// m に掛け合わせる（m が空なら写す）
void multiply_into(ImageF& m, const ImageF& map);
// F に S = exp(−k ×（1 − m）) を掛ける。influence は %（100で k = 1.5）
void apply_speed_map(ImageF& speed, const ImageF& m, double influence, int threads = 1);

} // namespace af2
