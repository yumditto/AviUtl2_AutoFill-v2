#include "core/tiles.h"

#include <algorithm>
#include <cmath>

#include "core/half.h"

namespace af2 {

void put_split(uint16_t* p, double v, double unit) {
	const double hi = std::floor(v / unit);
	p[0] = float_to_half(static_cast<float>(hi));
	p[1] = float_to_half(static_cast<float>(v - hi * unit));
}

int pad_table(std::vector<uint16_t>& data) {
	const size_t row = static_cast<size_t>(kTableWidth) * 4;
	const size_t rows = std::max<size_t>((data.size() + row - 1) / row, 1);
	data.resize(rows * row, 0);
	return static_cast<int>(rows);
}

void build_tiles(const std::vector<TileBox>& boxes, int width, int height, int limit, TileTable& out) {
	out.width = std::max((width + kTileSize - 1) / kTileSize, 1);
	out.height = std::max((height + kTileSize - 1) / kTileSize, 1);
	const size_t n = static_cast<size_t>(out.width) * static_cast<size_t>(out.height);
	std::vector<int> count(n, 0);
	auto each = [&](const TileBox& b, auto&& fn) {
		if (!(b.x1 > 0.0f) || !(b.y1 > 0.0f) || b.x0 >= static_cast<float>(width) || b.y0 >= static_cast<float>(height)) return;
		const int x0 = std::max(0, static_cast<int>(std::floor(b.x0 / kTileSize))), x1 = std::min(out.width - 1, static_cast<int>(std::floor(b.x1 / kTileSize)));
		const int y0 = std::max(0, static_cast<int>(std::floor(b.y0 / kTileSize))), y1 = std::min(out.height - 1, static_cast<int>(std::floor(b.y1 / kTileSize)));
		for (int y = y0; y <= y1; y++)
			for (int x = x0; x <= x1; x++) fn(static_cast<size_t>(y) * static_cast<size_t>(out.width) + static_cast<size_t>(x));
	};
	for (const TileBox& b : boxes) each(b, [&](size_t i) { count[i]++; });
	std::vector<int> start(n, 0), skip(n, 0);
	int total = 0;
	for (size_t i = 0; i < n; i++) {
		start[i] = total;
		skip[i] = std::max(count[i] - limit, 0);
		count[i] -= skip[i];
		total += count[i];
	}
	std::vector<int> index(static_cast<size_t>(total), 0), at = start;
	for (size_t k = 0; k < boxes.size(); k++)
		each(boxes[k], [&](size_t i) {
			if (skip[i] > 0) skip[i]--;	 // 多すぎる分は、下の物から省く
			else index[static_cast<size_t>(at[i]++)] = static_cast<int>(k);
		});
	out.tiles.assign(n * 4, 0);
	for (size_t i = 0; i < n; i++) {
		put_split(&out.tiles[i * 4], start[i], kTableWidth);
		out.tiles[i * 4 + 2] = float_to_half(static_cast<float>(count[i]));
	}
	out.list.assign(static_cast<size_t>(total) * 4, 0);
	for (size_t i = 0; i < index.size(); i++) put_split(&out.list[i * 4], index[i], kTableWidth);
	out.list_rows = pad_table(out.list);
	out.count = total;
}

} // namespace af2
