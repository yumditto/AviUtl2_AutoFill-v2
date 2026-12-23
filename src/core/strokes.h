// 手描きの塗り（S15）：クレヨンで塗るように、1本の線が行ったり来たりしながら形を埋める
// 普通に解いた T から「どのかたまりを先に塗るか」と「いつ塗り終わるか」だけを取り、T を線が通る順に置き換える
#pragma once
#include <cstdint>

#include "core/image.h"

namespace af2 {

struct StrokeParams {
	double width = 14.0;	 // 線の太さ（px）
	double gap = 0.8;		 // 線の間隔（太さに対する割合）
	double angle_deg = 0.0;	 // 線の向き（0 = 横、90 = 縦）
	double rough = 0.0;		 // 乱れ（0〜1）
	double grain = 0.0;		 // かすれ（0〜1）
	uint32_t seed = 0;
};

// 線の濃さ（0〜1）。線が重なる所は、2本目が通ったときに濃くなる
struct StrokeInk {
	ImageF first;	// 1本目が通ったあとの濃さ。線が通らないすき間は0、形の外と skip の所は1
	ImageF last;	// 全部の線が通ったあとの濃さ
	ImageF t_last;	// last になる T
};

// alpha：形。skip：線で塗らない所（輪郭を先に塗るときの帯。1 = 塗らない。空なら無し）
// part：かたまりの番号（かたまりごとに別の線で塗る。使わないときは nullptr）、part_count：その数
// t・speed：T と F。形の中を、線が通る順の値に置き換える（届かない所はそのまま）
void hand_strokes(const ImageF& alpha, const ImageF& skip, const Image<int32_t>* part, int part_count, const StrokeParams& p, ImageF& t,
				  ImageF& speed, StrokeInk& ink, int threads);

} // namespace af2
