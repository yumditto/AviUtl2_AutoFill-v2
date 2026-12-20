// 画像の色から値（0〜1）を取る（S9：明るさ始点、速度マップの元画像、レイヤーの種類、線画の境界）
#pragma once
#include <algorithm>
#include <cstdint>

namespace af2 {

// ui::Channel と同じ番号
enum class ColorChannel { Alpha = 0, Luma = 1, Red = 2, Green = 3, Blue = 4, Saturation = 5 };

// r, g, b, a は 0〜255（アルファで割っていない色）。times_alpha なら色の値にアルファを掛ける（透明な所は0）
inline float channel_value(uint8_t r, uint8_t g, uint8_t b, uint8_t a, ColorChannel c, bool times_alpha) {
	float v = 0.0f;
	switch (c) {
	case ColorChannel::Alpha: return a / 255.0f;
	case ColorChannel::Luma: v = (0.299f * r + 0.587f * g + 0.114f * b) / 255.0f; break;
	case ColorChannel::Red: v = r / 255.0f; break;
	case ColorChannel::Green: v = g / 255.0f; break;
	case ColorChannel::Blue: v = b / 255.0f; break;
	case ColorChannel::Saturation: {
		const int mx = std::max({ r, g, b }), mn = std::min({ r, g, b });
		v = mx > 0 ? static_cast<float>(mx - mn) / static_cast<float>(mx) : 0.0f;
		break;
	}
	}
	return times_alpha ? v * (a / 255.0f) : v;
}

} // namespace af2
