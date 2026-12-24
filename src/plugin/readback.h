// 入力の画像を CPU に読み戻す（S12）
#pragma once
#include <cstdint>
#include <vector>

#include "sdk.h"

namespace af2::readback {

// 描画対象のアルファ（0〜255）を alpha に読む。
// need_color なら色も pixels に読む（get_image_data）。色がいらないときは、HF64 のまま読んでアルファだけ取り出す方法と、
// どちらが速いかを最初の数フレームで測り、速い方を使う（中身が同じことも確かめる）
bool read_input(FILTER_PROC_VIDEO* v, int w, int h, bool need_color, std::vector<PIXEL_RGBA>& pixels, std::vector<uint8_t>& alpha);

// 入力の画像の要約（S15。src/core/digest.h）。画像ごとに1つ持つ
struct InputState {
	std::vector<uint16_t> digest;
	int width = 0, height = 0;
	bool color = false;
	bool valid = false;		 // digest が、下の値を作ったときの画像の物
	uint64_t alpha_hash = 0;  // アルファの中身
	uint64_t color_hash = 0;  // 色の中身（color のときだけ）
	int changed = 0;		 // 続けて変わった回数
	int rest = 0;			 // 要約を作らずに読む、残りの回数（毎フレーム変わる絵では、要約の分だけ損なので）
};

// 描画対象の画像が、state を作ったときと同じか。同じなら読み戻さなくてよい。
// 大きい画像だけで使う。GPU で画像を小さい要約にして、それだけを読む。使えないとき・違うときは false。
// 新しい要約を state に入れたら fresh = true（中身の値も入れ終わってから、state.valid を true にすること）
bool input_unchanged(FILTER_PROC_VIDEO* v, int w, int h, bool need_color, InputState& state, bool& fresh);

} // namespace af2::readback
