// 境界の拡張と橋（docs/01_構成案.md 3.1・3.4）。橋は A に足すだけで、見た目には出ない
#pragma once
#include <cstdint>
#include <vector>

#include "core/image.h"

namespace af2 {

// 境界の拡張：px > 0 で太らせ、px < 0 で細らせる（A ≧ 0.5 を形と見なす）
void expand_border(ImageF& alpha, double px, int threads = 1);

// 8近傍でつながった形に番号をつける（形でない所は −1）。戻り値は形の数
// 番号は、上の行から左から見て最初に出てきた順
int label_components(const Image<uint8_t>& mask, std::vector<int32_t>& label);

// 線分（ピクセル座標。左上が0）
struct Segment {
	double x0, y0, x1, y1;
};

struct AutoBridgeStats {
	int components = 0;	 // 形（A ≧ 0.5 の8近傍のつながり）の数
	int bridges = 0;	 // 選んだ隙間の数
};

// 自動ブリッジ：形どうしの最短の隙間を、短い順に最小全域木で選ぶ。max_distance > 0 ならそれより長い隙間は使わない
AutoBridgeStats auto_bridges(const ImageF& alpha, double max_distance, std::vector<Segment>& out, int threads = 1);

// 線分を太さ thickness（px）で描く（なめらかな端。重なりは大きい方）
void draw_segments(const std::vector<Segment>& segments, double thickness, ImageF& bridge);

// 別レイヤーの値を中心合わせ・等倍で置く（外は0）
void place_centered(int width, int height, const ImageF& value, ImageF& out);

// A = max(A, 橋)
void add_bridge(ImageF& alpha, const ImageF& bridge);

// 角だけで触れている形（ドット絵など）をつなぐ。FMM は上下左右にしか進まないので、角のすき間に1pxの橋を置く。
// wall：線画の線（形を分ける物なので、ここには置かない）。空なら無し
void bridge_corners(const ImageF& shape, const ImageF& wall, ImageF& bridge);

// どの形にも触れていない橋を消す（点がそこへ動いたり、かたまりに数えられたりして、何も出なくなるのを防ぐ）
void drop_loose_bridge(const ImageF& shape, ImageF& bridge);

} // namespace af2
