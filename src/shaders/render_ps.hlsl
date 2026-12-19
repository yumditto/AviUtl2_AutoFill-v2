// 塗りの描画（塗り1、確認表示）。色と先端の計算は src/core/fill.cpp と同じ
// t0 = 元画像（乗算済み）
// t1 = T と F（R = hi、G = lo × 2048、B = F、A = 1 + 始点の強さ。src/core/half.h）
//      「元画像に重ねる」が速度マップのときは A = 速度マップ（0〜1）
// t2 = 表（幅 table_n、高さ2）。1行目 = 塗られた秒（R = hi、G = lo × 2048、× sec_scale）、2行目 = グラデーション（色はアルファで割っていない値）
Texture2D<float4> src : register(t0);
Texture2D<float4> arrival : register(t1);
Texture2D<float4> table : register(t2);

cbuffer Params : register(b0) {
	float t_now;	  // 今の t
	float t_scale;	  // T = (hi + lo/2048) × t_scale
	float t_vis_max;  // 見えている所の T の最大（色の帯に使う）
	int view;		  // 0 = 結果、1 = 到達時間、2 = 始点、3 = 速度マップ（B に速度マップが入る）、4 = 境界とブリッジ（R = 形、G = 橋）
	int antialias;	  // 1 = 先端をなめらかにする
	int fill_mode;	  // 0 = 元画像、1 = 単色、2 = グラデーション
	int mapping;	  // 0 = 軌跡、1 = 到達順、2 = フィット
	int composite;	  // 0 = なし、1 = 元画像、2 = 速度マップ
	float4 color;	  // 単色（アルファで割っていない値、0〜1）
	float now_sec;	  // 今の秒
	float duration;	  // 持続時間（秒）
	float sec_scale;  // 表の秒に掛ける数
	float t_min;	  // 届いた所の T の最小（フィット）
	float edge_blur;  // 縁のぼかし（px）
	int table_n;	  // 表の幅
	int grad_n;		  // グラデーションの数
	int unused;
};
// 10本の色の帯（赤→黄→緑→水色→青→紫）
float3 band_color(float u) {
	float b = floor(saturate(u) * 10.0) / 10.0;
	float h = b * 5.0;
	float3 c = saturate(float3(abs(h - 3.0) - 1.0, 2.0 - abs(h - 2.0), 2.0 - abs(h - 4.0)));
	return c * (((uint(saturate(u) * 10.0) & 1u) != 0u) ? 0.8 : 1.0);
}

// T → 塗られた秒（表を直線でつなぐ）
float sec_of(float T) {
	float x = saturate(T / max(t_scale, 1e-6)) * (table_n - 1);
	int i = min(int(x), table_n - 2);
	float w = x - i;
	float4 p0 = table.Load(int3(i, 0, 0));
	float4 p1 = table.Load(int3(i + 1, 0, 0));
	float s0 = (p0.r + p0.g / 2048.0) * sec_scale;
	float s1 = (p1.r + p1.g / 2048.0) * sec_scale;
	return lerp(s0, s1, w);
}

float front_cover(float T, float F) {
	float px = (t_now - T) * F;	 // 先端からの距離（px）
	if (edge_blur > 0.0) return saturate(px / edge_blur + 0.5);
	if (antialias != 0) return saturate(px + 0.5);
	return T <= t_now ? 1.0 : 0.0;
}

float4 gradient_at(float u) {
	float x = saturate(u) * (grad_n - 1);
	int i = min(int(x), grad_n - 2);
	float w = x - i;
	return lerp(table.Load(int3(i, 1, 0)), table.Load(int3(i + 1, 1, 0)), w);
}

// 塗りの色（乗算済み）。出力 = 色 × 入力のアルファ
float4 fill_color(float4 c, float T) {
	if (fill_mode == 0) return c;
	float4 k = color;
	if (fill_mode == 2) {
		float d = max(duration, 1e-4);
		float s = sec_of(T);
		float u = 0.0;
		if (mapping == 0) u = (now_sec - s) / d;
		else if (mapping == 1) u = s / d;
		else {
			float tf = min(t_now, t_vis_max);	// 全部埋まったあとは広がりを保つ
			u = tf > t_min ? (tf - T) / (tf - t_min) : 1.0;
		}
		k = gradient_at(saturate(u));
	}
	float al = saturate(k.a) * c.a;
	return float4(saturate(k.rgb) * al, al);
}

// 下地（元画像に重ねる）
float4 under(float4 c, float4 a) {
	if (composite == 1) return c;
	if (composite == 2) {
		float m = saturate(a.a);
		return float4(float3(m, m, m) * c.a, c.a);
	}
	return float4(0, 0, 0, 0);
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

	if (never) return under(c, a);
	float cover = front_cover(T, F);
	float4 fill = fill_color(c, T);
	float4 o = fill * cover;
	// 下地の上に通常の合成で重ねる
	float4 u = under(c, a);
	return o + u * (1.0 - o.a);
}
