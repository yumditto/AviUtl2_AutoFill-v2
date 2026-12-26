// 入力の画像の要約（S15）：前のフレームと同じ絵なら、CPU に読み戻さずに済ませる。src/core/digest.cpp と同じ計算
// t0 = 入力の画像（乗算済み）。出力の1ピクセル = 入力の block × block px
Texture2D<float4> image : register(t0);

cbuffer Params : register(b0) {
	int block;	// 16
	int color;	// 1 = 色も入れる
	int2 unused;
};

uint level(float v) { return uint(saturate(v) * 255.0 + 0.5); }

float4 psmain(float4 pos : SV_Position) : SV_Target {
	uint w, h;
	image.GetDimensions(w, h);
	int2 origin = int2(pos.xy) * int2(block, block);
	int x1 = min(origin.x + block, int(w)), y1 = min(origin.y + block, int(h));
	uint h1 = 2166136261u, h2 = 2654435769u;
	for (int y = origin.y; y < y1; y++) {
		for (int x = origin.x; x < x1; x++) {
			float4 p = image.Load(int3(x, y, 0));
			uint value = level(p.a);
			h1 = (h1 ^ value) * 16777619u;
			if (color != 0) value += level(p.r) * 256u + level(p.g) * 65536u + level(p.b) * 16777216u;
			h2 = (h2 ^ value) * 2246822519u;
			h2 = h2 ^ (h2 >> 13);
		}
	}
	h1 = h1 ^ (h1 >> 15);
	h2 = h2 ^ (h2 >> 16);
	return float4(float(h1 & 2047u), float((h1 >> 11) & 2047u), float(h2 & 2047u), float((h2 >> 11) & 2047u));
}
