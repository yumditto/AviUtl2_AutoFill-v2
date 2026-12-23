// 動く物の表の読み方（S15。src/core/tiles.h）
// 使う側で用意する物：Texture2D<float4> tiles（タイルごとの始まりと数）、tile_list（物の番号の並び）
int2 table_at(int i) { return int2(int(uint(i) & 1023u), int(uint(i) >> 10)); }
int split_int(float2 v) { return int(round(v.x)) * 1024 + int(round(v.y)); }
float2 split_pos(float4 v) { return float2(v.x * 64.0 + v.y, v.z * 64.0 + v.w); }
// (x, y) のタイルの、並びの始まり（x）と数（y）
int2 tile_range(int2 p) {
	float4 t = tiles.Load(int3(int(uint(p.x) >> 5), int(uint(p.y) >> 5), 0));
	return int2(split_int(t.rg), int(round(t.b)));
}
int tile_item(int i) {
	float4 v = tile_list.Load(int3(table_at(i), 0));
	return split_int(v.rg);
}
