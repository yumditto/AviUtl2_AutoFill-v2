// 到達時間 T の計算（Fast Marching Method、docs/01_構成案.md 3章）
// |∇T| = 1/F を、始点から外へ向かって解く。F = 0 の所には届かない（T = 無限大）
#pragma once
#include <cstdint>
#include <limits>
#include <vector>

#include "core/image.h"

namespace af2 {

constexpr float kNever = std::numeric_limits<float>::infinity();

// 始点。座標は画像の左上を(0,0)とする連続座標（ピクセル(i,j)の中心は(i+0.5, j+0.5)）
struct Source {
	double x = 0.0;
	double y = 0.0;
	double radius = 0.0;  // この半径の中は t0 で塗られる
	double t0 = 0.0;	  // 始まる t（遅延を t に直した物）
	int part = -1;		  // ≧ 0 なら、この番号のかたまりの中だけに置く（src/core/parts.h）
	// 動く点（S15）：前の円 (px, py)・半径 pr から動いてきた。円が通り過ぎた時刻（pt〜t0）を、ピクセルごとに入れる
	bool swept = false;
	double px = 0.0, py = 0.0, pr = 0.0, pt = 0.0;
};

class SpeedMotion;	// 時間で変わる速度マップ（src/core/trail.h。S15）

struct FmmStats {
	int known = 0;		 // 届いたピクセルの数
	float t_max = 0.0f;	 // 届いた所の T の最大
};

// speed：各ピクセルの F（0以上。0なら届かない）
// initial：ピクセルごとの始まる t（ノイズ・レイヤーの始点。始点でない所は kNever）。空なら使わない
// out：T（届かない所は kNever）
// part：各ピクセルのかたまりの番号（Source::part を使うとき）
// motion：時間で変わる速度マップ。speed に、先端が着いた時の値を掛けて進む
// fence：true なら、part の番号が違う所へは広げない（かたまりどうしが触れているとき。S16）
FmmStats fast_marching(const ImageF& speed, const std::vector<Source>& sources, ImageF& out, const ImageF* initial = nullptr,
					   const Image<int32_t>* part = nullptr, const SpeedMotion* motion = nullptr, bool fence = false);

// known の値が kNever でない所を「確定」として、その外へ広げる（確定した所の値は変えない。S8）
// speed が0の所には広げない（範囲を絞るのに使う）
FmmStats fast_marching_from(const ImageF& speed, const ImageF& known, ImageF& out, const SpeedMotion* motion = nullptr,
							const Image<int32_t>* fence = nullptr);

} // namespace af2
