// 色ごとのかたまり（S16）：つながった形を、色の境目で分ける
#pragma once
#include <cstdint>
#include <vector>

#include "core/image.h"
#include "core/parts.h"

namespace af2 {

// ui::PartSplitUi と同じ番号
enum class PartSplit { Apart = 0, Color = 1, SameColor = 2 };

// 色の境目で分けた番号（0から）を、A ≧ 0.5 の各ピクセルに付ける。それ以外は −1。戻り値は番号の数
// color：アルファで割った後の色（0xRRGGBB）。diff：色の差（0〜1）。隣との差がこれより小さい所は同じ色と見なす
//   1. 周り8つとの差が小さいピクセル（中身）を、となり同士でつなぐ
//   2. 中身から、差が小さいピクセルへ広げる（とがった角など）
//   3. 残り（なめらかな縁、細い線）は、近い方の番号に入れる
int color_regions(const Image<uint32_t>& color, const ImageF& alpha, double diff, Image<int32_t>& label, int threads = 1);

// color_regions の番号を、かたまりにする（split_parts の色ごと版）
// reach：塗りが通れる所（計算解像度の大きさ。label・color は出力の大きさ）
// min_area：これより小さい（reach の px）かたまりは、となりの似た色のかたまりに入れる。一緒に始まるかたまりに同じ group を付ける
void split_color_parts(const ImageF& reach, const Image<int32_t>& label, const Image<uint32_t>& color, double min_area, Image<int32_t>& part,
					   std::vector<Part>& parts, std::vector<Source>& loose, int threads = 1);
// 色の差が diff より小さいかたまりに、同じ group を付ける（広い物の色から順に決める）
void group_same_color(std::vector<Part>& parts, double diff);

// かたまりの色の平均を求める（明るい順・暗い順で使う）
void measure_part_colors(const ImageF& reach, const Image<int32_t>& part, const Image<uint32_t>& color, std::vector<Part>& parts);

} // namespace af2
