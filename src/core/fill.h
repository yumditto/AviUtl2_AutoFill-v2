// 塗りの色と先端（docs/01_構成案.md 5章）。シェーダー（src/shaders/render_ps.hlsl）と同じ計算を CPU でも持つ（見本のPNGとテスト用）
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

namespace af2 {

// グラデーションの色（色はアルファで割っていない値、0〜1。位置は0〜1）
struct GradientStop {
	float pos;
	float r, g, b, a;
};

// 位置の順に並べ、n 個の表にする（1つ = r,g,b,a）。位置が全部同じなら等間隔に並べ直す。色が無ければ白
void build_gradient_lut(std::vector<GradientStop> stops, int n, std::vector<float>& rgba);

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

// 表の値（0〜1 に直した物）を2つの16bit浮動小数に分ける（T と同じ hi/lo。src/core/half.h）
void split_half(float u, uint16_t& hi, uint16_t& lo);

} // namespace af2
