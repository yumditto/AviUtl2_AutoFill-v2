// 画面を四角（タイル）に分けて、動く物（かけら・粒）がかかる所を並べた表（S15）
// シェーダーは、自分のタイルに並んだ物だけを調べればよい（物の数が多くても重くならない）
#pragma once
#include <cstdint>
#include <vector>

namespace af2 {

constexpr int kTileSize = 32;	   // px
constexpr int kTableWidth = 1024;  // 表の画像の幅

struct TileBox {
	float x0, y0, x1, y1;  // 物を囲む四角（画像の px）
};

// GPU に送る形（16bit浮動小数 × 4）
struct TileTable {
	int width = 0, height = 0;	   // タイルの数
	std::vector<uint16_t> tiles;   // R・G = 並びの始まり（1024 で割った数と余り）、B = 数
	std::vector<uint16_t> list;	   // 幅 1024。R・G = 物の番号（1024 で割った数と余り）
	int list_rows = 0;
	int count = 0;				   // 並びの長さ
};

// boxes[i] がかかるタイルに i を並べる。並びは番号の小さい順（後の物が上に描かれる）
// 1つのタイルに limit 個より多く重なるときは、番号の大きい方から limit 個だけにする
void build_tiles(const std::vector<TileBox>& boxes, int width, int height, int limit, TileTable& out);

// 番号や位置を、16bit浮動小数2つで正確に送る（大きい方 = floor(v / unit)）
void put_split(uint16_t* p, double v, double unit);
// 画像の幅にそろえて0で埋め、行の数を返す
int pad_table(std::vector<uint16_t>& data);

} // namespace af2
