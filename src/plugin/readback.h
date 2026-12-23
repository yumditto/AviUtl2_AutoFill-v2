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

} // namespace af2::readback
