// グラデーションの色をつなぐ色空間（S17）
#pragma once

namespace af2 {

// ui::GradientSpace と同じ番号
//   Rgb：色の値をそのまま直線でつなぐ（前からの動き）　Linear：光の量で直線（混ぜた所が暗くならない）
//   OkLab：見た目の明るさと色が均一に変わる　OkLch：OkLab の色相で回る（間もあざやか。近い方へ回る）
//   Hsv：色相で回る（近い方へ）　HsvLong：色相を遠い方へ回る（虹のようになる）
enum class ColorSpace { Rgb = 0, Linear = 1, OkLab = 2, OkLch = 3, Hsv = 4, HsvLong = 5 };

// a と b（r, g, b。0〜1）を w（0〜1）で混ぜる。端では元の色とぴったり同じ。結果も0〜1
void mix_color(ColorSpace space, const float a[3], const float b[3], float w, float out[3]);

} // namespace af2
