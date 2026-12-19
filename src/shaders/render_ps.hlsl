// 塗りの描画（塗り1を元画像で塗る、確認表示）
// t0 = 元画像（乗算済み）、t1 = T と F（R = hi、G = lo × 2048、B = F、A = 1 + 始点の強さ。src/core/half.h）
Texture2D<float4> src : register(t0);
Texture2D<float4> arrival : register(t1);

cbuffer Params : register(b0) {
	float t_now;	  // 今の t
	float t_scale;	  // T = (hi + lo/2048) × t_scale
	float t_vis_max;  // 見えている所の T の最大（色の帯に使う）
	int view;		  // 0 = 結果、1 = 到達時間、2 = 始点、3 = 速度マップ（B に速度マップが入る）、4 = 境界とブリッジ（R = 形、G = 橋）
	int antialias;	  // 1 = 先端をなめらかにする
	int3 unused;
};

// 10本の色の帯（赤→黄→緑→水色→青→紫）
float3 band_color(float u) {
	float b = floor(saturate(u) * 10.0) / 10.0;
	float h = b * 5.0;
	float3 c = saturate(float3(abs(h - 3.0) - 1.0, 2.0 - abs(h - 2.0), 2.0 - abs(h - 4.0)));
	return c * (((uint(saturate(u) * 10.0) & 1u) != 0u) ? 0.8 : 1.0);
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float4 c = src.Load(p);
	float4 a = arrival.Load(p);
	if (view == 4) {
		// 境界とブリッジ：形（境界の拡張のあと）を白、橋を水色。元画像が透明な所にも出す
		float s = saturate(a.r);
		float b = saturate(a.g - s);
		float3 col = float3(s, s, s) + b * float3(0.2, 0.8, 1.0);
		float alpha = saturate(s + b);
		return float4(col, alpha);
	}

	bool never = a.r > 2.0;
	float T = (a.r + a.g / 2048.0) * t_scale;
	float F = a.b;

	if (view == 1) {
		if (c.a <= 0.0) return float4(0, 0, 0, 0);
		float3 col = never ? float3(0.5, 0.5, 0.5) : band_color(T / max(t_vis_max, 1e-6));
		if (!never && abs(t_now - T) * F < 1.0) col = float3(1, 1, 1);  // 今の先端
		return float4(col * c.a, c.a);
	}

	if (view == 2) {
		// 始点：元画像を暗い灰色にして、始点を赤で重ねる
		if (c.a <= 0.0) return float4(0, 0, 0, 0);
		float s = saturate(a.a - 1.0);
		float g = dot(c.rgb / c.a, float3(0.299, 0.587, 0.114)) * 0.35;
		return float4(lerp(float3(g, g, g), float3(1, 0, 0), s) * c.a, c.a);
	}

	if (view == 3) {
		// 速度マップ：白 = 速い（1）、黒 = 遅い（0）
		if (c.a <= 0.0) return float4(0, 0, 0, 0);
		float m = saturate(a.b);
		return float4(float3(m, m, m) * c.a, c.a);
	}

	if (never) return float4(0, 0, 0, 0);
	float cover = antialias ? saturate((t_now - T) * F + 0.5) : (T <= t_now ? 1.0 : 0.0);
	return c * cover;
}
