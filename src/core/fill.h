// 塗りの色と先端（docs/01_構成案.md 5章）。シェーダー（src/shaders/render_ps.hlsl）と同じ計算を CPU でも持つ（見本のPNGとテスト用）
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "core/color_space.h"

namespace af2 {

// グラデーションの色（色はアルファで割っていない値、0〜1。位置は0〜1）
struct GradientStop {
	float pos;
	float r, g, b, a;
};

// 位置の順に並べ、n 個の表にする（1つ = r,g,b,a）。位置が全部同じなら等間隔に並べ直す。色が無ければ白
// space：色をつなぐ色空間（S17）。アルファはいつも直線でつなぐ
void build_gradient_lut(std::vector<GradientStop> stops, int n, std::vector<float>& rgba, ColorSpace space = ColorSpace::Rgb);

// T（0〜t_scale）→ 塗られた秒 の表。n 個の点で、間は直線でつなぐ
struct SecTable {
	std::vector<float> sec;	 // sec[i] = 秒(i / (n − 1) × t_scale)
	float t_scale = 1.0f;
	float sec_scale = 1.0f;	 // シェーダーに送るときに割る数（|秒| の最大。0なら1）
};
void build_sec_table(const std::function<double(double)>& sec_of_t, float t_scale, int n, SecTable& out);
float sec_lookup(const SecTable& table, float t);

// グラデーションの割り当て（ui::GradientMapping と同じ番号）
enum class Mapping { Trail = 0, Order = 1, Fit = 2 };

// 色を取る位置 u（0〜1）
//   軌跡：塗られてからの秒 ÷ 持続時間（塗られたばかり = 0）
//   到達順：塗られた秒 ÷ 持続時間
//   フィット：（t − T）÷（t − Tの最小）。いちばん早く塗られた所 = 1、先端 = 0
float gradient_u(Mapping mapping, float now_sec, float sec_t, float t_now, float t, float t_min, float duration);

// 先端の被覆率。edge_blur（px）> 0 ならその幅でぼかす。アンチエイリアスがオフで edge_blur = 0 なら硬い縁
float front_cover(float t_now, float t, float f, bool antialias, float edge_blur);

// 塗りの帯（S6）。帯 k は「塗られてからの秒」が 開始 〜 終了 の所。t で持つ
//   t_start：帯の先端（今 − 開始秒 − k × 持続時間 の t）。t_end：帯の後ろ（終了なしなら −無限）
struct Band {
	float t_start, t_end;
};
constexpr int kMaxBands = 50;
// start・end は持続時間に対する %（end = 0 は「なし」）。repeat 回、持続時間ずつ遅らせて繰り返す
std::vector<Band> make_bands(double now_sec, double start_pct, double end_pct, int repeat, double duration,
							 const std::function<double(double)>& t_of_sec);

// 先端の網点（S10）。先端から width px の間を、模様でだんだん埋める（先端 = 0、width より後ろ = 全部）
enum class TipPattern { Dots = 0, Dither = 1, Lines = 2 };
struct TipStyle {
	float width = 0.0f;		 // 0 なら使わない
	float size = 10.0f;		 // 模様の1つの大きさ（px）
	float angle_deg = 45.0f;  // 網点・線の向き
	TipPattern pattern = TipPattern::Dots;
};
// c（0〜1：埋める割合）の所の被覆率。x・y は画像の中心からの位置（ピクセルの中心）
float tip_pattern_cover(float c, float x, float y, const TipStyle& tip, bool antialias);

// 帯の被覆率（帯の和）。grow（px）> 0 で帯を太らせ、< 0 で細らせる。
// tip があれば、帯の先端を網点にする（x・y は tip_pattern_cover と同じ）
float band_cover(float t, float f, float grow, const std::vector<Band>& bands, bool antialias, float edge_blur,
				 const TipStyle* tip = nullptr, float x = 0.0f, float y = 0.0f);

// 合成モード（ui::Blend と同じ番号）。色は乗算済み（r,g,b ≦ a）
enum class Blend { Normal = 0, Add, Sub, Mul, Screen, Overlay, Lighten, Darken, Diff, Silhouette, Stencil };
struct Rgba {
	float r, g, b, a;
};
// acc の上に layer を重ねる。opacity は 0〜1
Rgba blend(const Rgba& acc, const Rgba& layer, Blend mode, float opacity);

// 表の値（0〜1 に直した物）を2つの16bit浮動小数に分ける（T と同じ hi/lo。src/core/half.h）
void split_half(float u, uint16_t& hi, uint16_t& lo);

} // namespace af2
