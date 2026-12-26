// かたまりごとの遅延（S12）：1枚の画像の中の離れた形（かたまり）を、順番に始める
// かたまり = 塗りが通れる所（形＋橋）で A ≧ 0.5 の8近傍のつながり。「まとめる距離」以内の隙間は橋でつなぐので1つになる
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

#include "core/fill.h"
#include "core/fmm.h"
#include "core/image.h"

namespace af2 {

// かたまりの数の上限（GPU に送る表の幅）。超えた分は最後のかたまりに入れる
constexpr int kMaxParts = 4096;

struct Part {
	double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;	// 囲む四角（px。x1・y1 は右下の外側）
	double area = 0.0;								// 面積（px）
	double r = 0.0, g = 0.0, b = 0.0;				// 色の平均（0〜1。明るい順・暗い順と、色ごとのときだけ。S16）
	int group = -1;									// 一緒に始まるかたまりの番号（同じ色を一緒に。使わなければ −1。S16）
	void add(int x, int y) {
		x0 = std::min(x0, static_cast<double>(x));
		y0 = std::min(y0, static_cast<double>(y));
		x1 = std::max(x1, x + 1.0);
		y1 = std::max(y1, y + 1.0);
		area += 1.0;
	}
	double luma() const { return 0.299 * r + 0.587 * g + 0.114 * b; }
	double cx() const { return (x0 + x1) * 0.5; }
	double cy() const { return (y0 + y1) * 0.5; }
};

// part：各ピクセルのかたまりの番号（かたまりの外は、いちばん近いかたまり）。かたまりが無ければ全部0で、parts は画像全体の1つ
// loose：上限を超えて最後のかたまりに入れた形は、かたまりの始点からは届かないので、形ごとに1つずつ始点を足す
void split_parts(const ImageF& reach, Image<int32_t>& part, std::vector<Part>& parts, std::vector<Source>& loose, int threads = 1);

// ui::PartOrder と同じ番号
enum class PartOrder { Left = 0, Right, Top, Bottom, Center, Outside, Large, Small, Random, Bright, Dark };
// かたまりの順位（0から。遅延 = 順位 × かたまりの遅延）。位置は四角の中心で比べ、差が1px以下なら同じ順位
// （「i」の点と棒のように、縦に並ぶ物は一緒に始まる）。group の付いたかたまりは、合わせて1つの物として比べる
std::vector<double> part_ranks(const std::vector<Part>& parts, PartOrder order, uint32_t seed, double width, double height);

// 点の始点を、かたまりごとに置く。offsets の x・y は、かたまりの四角の中心からの位置。
// 置いた所がそのかたまりの中でなければ、かたまりの中のいちばん近いピクセルへ動かす。mask：置いてよい所（≧ 0.5）
std::vector<Source> part_sources(const ImageF& mask, const Image<int32_t>& part, const std::vector<Part>& parts,
								 const std::vector<Source>& offsets);

// 始点が1つも無いかたまり（ノイズなどが届かない所）の番号
std::vector<int> parts_without_seed(const ImageF& initial, const Image<int32_t>& part, int count);

// 番号を、T と一緒に送る16bit浮動小数の形にする（1.0 から数えて番号だけ後ろの値。シェーダーは f32tof16 で戻す）
inline uint16_t part_to_half(int part) { return static_cast<uint16_t>(0x3c00 + part); }

// GPU に送る、かたまりごとの表（16bit浮動小数×4、幅 = かたまりの数）
//   0行目：RG = 今の秒 ÷ sec_scale、BA = 今の t ÷ t_scale
//   1行目：RG = T の最小、BA = T の最大（÷ t_scale）
//   2行目：RG = 秒の表を引くときに T に掛ける数、BA = 退場の先端の t（÷ t_scale。S16）
//   3行目：RG = 退場の先端が進んだ量、BA = 退場の先端の終わりの t（÷ t_scale。S16）
//   4行目から：帯（RG = 先端の t、BA = 後ろの t。÷ t_scale）。塗りと縁取りは、帯のすぐ次の行の RG に退場の先端の t
// 2つの値は hi と lo × 2048。±1e30（帯なし・全部）は ±kPartFar にする
constexpr float kPartFar = 60000.0f;
constexpr int kPartHeadRows = 4;
void put_part_value(uint16_t* p, double value, double scale);
float get_part_value(const uint16_t* p, float scale);  // テスト用（シェーダーと同じ計算）

struct PartClock {
	double sec = 0.0, t = 0.0;		   // 今の秒と t
	double t_min = 0.0, t_max = 0.0;   // 見えている所の T の範囲
	double sec_k = 1.0;
	double t_out = -1e30;			   // 退場の先端の t（S16。−1e30 = まだ）
	double t_run = 0.0;				   // 退場の先端が、始まりから進んだ量
	double t_last = 0.0;			   // 退場の先端の、終わりの t
};
// rows[r][p] = r 本目の帯の、かたまり p の値
void build_part_table(const std::vector<PartClock>& clocks, const std::vector<std::vector<Band>>& rows, double t_scale, double sec_scale,
					  std::vector<uint16_t>& out);

} // namespace af2
