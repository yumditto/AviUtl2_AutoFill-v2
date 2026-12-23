// 別のレイヤーの画像を、この画像の大きさに置き直す（S15。全体「別レイヤーの位置」と、絵の切りかえ）
// t0 = レイヤーの画像（乗算済み）
Texture2D<float4> layer : register(t0);

cbuffer Params : register(b0) {
	float m_xx;	  // この画像の px → レイヤーの px（どちらも左上から）：(xx xy; yx yy) × 位置 ＋ (x, y)
	float m_xy;
	float m_yx;
	float m_yy;
	float m_x;
	float m_y;
	int tile;	  // 1 = 並べて繰り返す
	int samples;  // 1ピクセルを縦横いくつに分けて読むか（縮小するときのちらつき・ギザギザ対策。1〜4）
};

float4 read(int2 i, int2 size) {
	if (tile != 0) i -= size * int2(floor(float2(i) / float2(size)));
	bool inside = all(i >= 0) && all(i < size);
	return inside ? layer.Load(int3(i, 0)) : float4(0, 0, 0, 0);
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	uint lw, lh;
	layer.GetDimensions(lw, lh);
	int2 size = int2(int(lw), int(lh));
	float4 sum = float4(0, 0, 0, 0);
	float n = float(samples);
	for (int j = 0; j < samples; j++) {
		for (int i = 0; i < samples; i++) {
			float2 p = pos.xy - 0.5 + (float2(float(i), float(j)) + 0.5) / n;
			float2 s = float2(m_xx * p.x + m_xy * p.y + m_x, m_yx * p.x + m_yy * p.y + m_y) - 0.5;
			int2 a = int2(floor(s + 1e-3));
			float2 f = saturate(s - float2(a));
			f = f * step(float2(2e-3, 2e-3), f);  // ぴったりの位置では、隣の画素を混ぜない
			sum += lerp(lerp(read(a, size), read(a + int2(1, 0), size), f.x), lerp(read(a + int2(0, 1), size), read(a + int2(1, 1), size), f.x), f.y);
		}
	}
	return sum / (n * n);
}
