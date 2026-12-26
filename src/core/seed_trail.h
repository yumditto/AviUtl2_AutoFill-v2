// 動かした始点の跡（S17）：ノイズ・明るさ・辺・レイヤーの始点に移動があるとき、「その場所が初めて始点になった時刻」を T の初期値にする
//   塗られた所は、始点の設定がその後で変わっても戻らない
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "core/image.h"
#include "core/placement.h"
#include "core/seeds.h"

namespace af2 {

// 時刻 = t + u × 100%の t（src/core/trail.h の TrailPoint と同じ持ち方）
struct TrailTime {
	double t = 0.0, u = 0.0;
};
// ノイズ・明るさ・辺の始点の、時刻ごとの設定
struct SeedFrame {
	TrailTime at;
	NoiseSeedParams noise;
	double value_duration = 2.0, value_contrast = 100.0;
	double edge_angle = 0.0;
};
// 別のレイヤーの、時刻ごとの置き方。place.on = false の所は、相手が画面に無い
struct PoseFrame {
	TrailTime at;
	Placement place;
};

struct SeedTrail {
	// 100%の t（出力の px。かたまりごと、分けないときは1つ）を受け取り、ピクセルごとの始まる t（計算解像度の px。始点でない所は kNever）を作る
	std::function<void(const std::vector<double>& full, ImageF& initial)> solve;
	ImageF strength;  // 始点の強さ（確認表示用。いちばん強くなった時の値）
};

// alpha：計算解像度の形。scale：計算解像度の倍率。sec_to_t：秒 → t（出力の px）。part：かたまりの番号（無ければ nullptr）
// 返した solve を使う間、alpha・value・part は残しておくこと
SeedTrail noise_trail(const ImageF& alpha, const std::vector<SeedFrame>& frames, double scale, const std::function<double(double)>& sec_to_t,
					  const Image<int32_t>* part, int threads);
SeedTrail value_trail(const ImageF& value, const ImageF& alpha, bool invert, const std::vector<SeedFrame>& frames, double scale,
					  const std::function<double(double)>& sec_to_t, const Image<int32_t>* part, int threads);
// 辺（一方向）：線の向きが時刻で変わる。形のかたまりごとに、その時の向きの線が最初に触れた所から始める。fence：part の境目も形の境目にする
SeedTrail edge_trail(const ImageF& alpha, const std::vector<SeedFrame>& frames, double scale, const Image<int32_t>* part, bool fence);
// レイヤー：value（置き直す前の値）の 0.5 以上の所が通った跡
SeedTrail layer_trail(int width, int height, const ImageF& value, const std::vector<PoseFrame>& frames, double scale, const Image<int32_t>* part,
					  int threads);

} // namespace af2
