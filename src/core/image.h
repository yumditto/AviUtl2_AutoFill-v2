// 画像の入れ物（OSに依存しない）
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace af2 {

struct Rgba8 {
	uint8_t r, g, b, a;
};

template <typename T>
struct Image {
	int width = 0;
	int height = 0;
	std::vector<T> pixels;

	Image() = default;
	Image(int w, int h, T fill = T{}) : width(w), height(h), pixels(static_cast<size_t>(w) * static_cast<size_t>(h), fill) {}

	bool empty() const { return pixels.empty(); }
	size_t index(int x, int y) const { return static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x); }
	T& at(int x, int y) { return pixels[index(x, y)]; }
	const T& at(int x, int y) const { return pixels[index(x, y)]; }
	bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < width && y < height; }
};

using ImageF = Image<float>;
using ImageRgba8 = Image<Rgba8>;

} // namespace af2
