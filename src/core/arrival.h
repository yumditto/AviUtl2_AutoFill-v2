// T の入力を作る（docs/01_構成案.md 3.1）：アルファから F、始点の位置合わせ
#pragma once
#include <cstdint>
#include <utility>
#include <vector>

#include "core/fill_plan.h"
#include "core/fmm.h"
#include "core/image.h"

namespace af2 {

// 通れると見なす A の最小（8bit のアルファの最小 1/255 より小さい）。これより小さい所は A = 0 と同じ
constexpr float kMinCover = 1.0f / 1024.0f;

// F = S ×（A +（1 − A）×（1 − 境界の強さ））。S1では S = 1
// alpha：0〜1、border_strength：0〜1
void speed_from_alpha(const ImageF& alpha, double border_strength, ImageF& speed);

// 始点の下が透明（A < 0.5）なら、いちばん近い A ≧ 0.5 のピクセルの中心へ動かす。
// A ≧ 0.5 が無ければ A > 0 の所へ。どこにも無ければ動かさない。動かしたら true
bool snap_to_opaque(const ImageF& alpha, double& x, double& y);

// 見えている所（A > 0）で届いた T の最大（進行度モードの100%）。届いた所が無ければ0
float visible_t_max(const ImageF& alpha, const ImageF& t);
// 形（A ≧ 0.5）で届いた所の T を、形の外へ速さ1で延ばす（塗りの拡大で、形の外の T をなめらかにする）
// 形の外は min（形のピクセルの T + 距離）に近い値。形の中は元の T のまま。届かない所は kNever
// dist（shape_geometry の距離）と limit を渡すと、形から limit px までの所だけ広げる（S8。残りは kNever）
void extend_outside(const ImageF& alpha, const ImageF& t, ImageF& out, const ImageF* dist = nullptr, float limit = 0.0f);

// 線画の線（S9）。形（A ≧ 0.5）の中で、明るさ（アルファで割った輝度 0〜1）がしきい値より暗い（dark = false なら明るい）所を1
ImageF line_walls(const ImageF& alpha, const ImageF& luma, bool dark, double threshold);
// 線のピクセルの T を、いちばん近い線でない形のピクセルの T + 距離にする（線は、両側の塗りと一緒に半分ずつ埋まる）
// part：かたまりの番号（S12）。あれば、近くの塗られた側は同じかたまりからだけ取る
void fill_walls(const ImageF& alpha, const ImageF& wall, ImageF& t, const Image<int32_t>* part = nullptr, ImageF* speed = nullptr);

// 薄い縁と、離れた薄い点を、近い形（A ≧ 0.5）と一緒に塗る（S12）
//   縁：形から2px以内の薄いピクセル（0 < A < 0.5）は、近い形のピクセルの T + 距離と F にする。
//       そのままだと F = A がとても小さく、縁だけ最大255も遅れる（進行度の100%がその分だけ後ろにずれ、早く埋まって見える）
//   点：islands なら、届かない薄いピクセルにも、いちばん近い形のピクセルの T + 距離と F を入れる
//       （自動ブリッジは A ≧ 0.5 の形だけをつなぐので、薄いだけの点は最後まで塗られなかった）。max_distance > 0 ならその距離まで
//   ほとんど見えない所（A < 1/32）：縮小した画像の縁のにじみなど。いちばん近い、もう少し濃い所の T + 距離にする
//       （F = A = 1/255 だと1pxに255かかり、見えないピクセルが進行度の100%を決めてしまう）
// part：かたまりの番号。あれば同じかたまりの形からだけ取る。ただし moved があれば、届かない所はいちばん近い形のかたまりへ移し、
//       （ピクセル, 新しい番号）を moved に足す。speed は直す所があるときだけ out_speed に写す（無ければ空にする）
void settle_faint(const ImageF& alpha, const ImageF& speed, ImageF& t, ImageF& out_speed, bool islands, double max_distance,
				  const Image<int32_t>* part = nullptr, int threads = 1, std::vector<std::pair<size_t, int32_t>>* moved = nullptr);

// 見えている所（A > 0）で届いた T の最小（グラデーションのフィット）。届いた所が無ければ0
float visible_t_min(const ImageF& alpha, const ImageF& t);
// 上の2つと F の範囲、全部届いたかを1回で調べる（描く塗りを減らすのに使う。src/core/fill_plan.h）
VisibleRange visible_range(const ImageF& alpha, const ImageF& t, const ImageF& speed, int threads = 1);
// かたまりごとの範囲（S12）。count：かたまりの数
std::vector<VisibleRange> part_visible_ranges(const ImageF& alpha, const ImageF& t, const ImageF& speed, const Image<int32_t>& part, int count);

} // namespace af2
