// 塗り1つを描く（S6）と確認表示。色・帯・先端の計算は src/core/fill.cpp と同じ
// t0 = 元画像（乗算済み）
// t1 = T と F（R = hi、G = lo × 2048、B = F、A = 1 + 始点の強さ。src/core/half.h）
//      確認表示の速度マップ・境界とブリッジでは中身を入れ替えて送る（engine.cpp）
// t2 = 表（幅 table_n）。1行目 = 塗られた秒（R = hi、G = lo × 2048、× sec_scale）、2〜6行目 = 塗り1〜5のグラデーション
// t3 = 形（R = 符号つき距離、G・B = 外のピクセルから近い形のピクセルへのずれ。src/core/distance.h の shape_geometry）
// 出力 = この塗りだけの絵（乗算済み）
Texture2D<float4> src : register(t0);
Texture2D<float4> arrival : register(t1);
Texture2D<float4> table : register(t2);
Texture2D<float4> geom : register(t3);

cbuffer Params : register(b0) {
	float t_now;	  // 今の t
	float t_scale;	  // T = (hi + lo/2048) × t_scale
	float t_vis_max;  // 見えている所の T の最大
	int view;		  // 0 = 塗り、1 = 到達時間、2 = 始点、3 = 速度マップ（B に速度マップ）、4 = 境界とブリッジ（R = 形、G = 橋）
	int antialias;	  // 1 = 先端をなめらかにする
	int fill_mode;	  // 0 = 元画像、1 = 単色、2 = グラデーション
	int mapping;	  // 0 = 軌跡、1 = 到達順、2 = フィット
	int band_count;	  // 帯の数（繰り返し）
	float4 color;	  // 単色（アルファで割っていない値、0〜1）
	float now_sec;	  // 今の秒
	float duration;	  // 持続時間（秒）
	float sec_scale;  // 表の秒に掛ける数
	float t_min;	  // 届いた所の T の最小（フィット）
	float edge_blur;  // 縁のぼかし（px）
	int table_n;	  // 表の幅
	int grad_n;		  // グラデーションの数
	int grad_row;	  // この塗りのグラデーションの行
	float grow;		  // 拡大縮小（px）
	float displace;	  // ディスプレイス（px）
	float displace_size;  // ディスプレイスの模様の大きさ（px）
	uint seed;		  // ディスプレイスのシード
	int mask;		  // 1 = シルエット・ステンシル用（元画像のアルファを掛けない。下の塗りはもうアルファで切られているため）
	int3 unused;
	float4 bands[50]; // x = 帯の先端の t、y = 帯の後ろの t（なしは −1e30）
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

float edge_of(float px) {
	if (edge_blur > 0.0) return saturate(px / edge_blur + 0.5);
	if (antialias != 0) return saturate(px + 0.5);
	return px >= 0.0 ? 1.0 : 0.0;
}

// 帯の被覆率（帯の和）。e は太らせる量（px）
float band_cover(float T, float F, float e) {
	float c = 0.0;
	for (int k = 0; k < band_count; k++) {
		float front = edge_of((bands[k].x - T) * F + e);
		float back = bands[k].y > -1e29 ? edge_of((bands[k].y - T) * F - e) : 0.0;
		c = max(c, front * (1.0 - back));
	}
	return c;
}

float4 gradient_at(float u) {
	float x = saturate(u) * (grad_n - 1);
	int i = min(int(x), grad_n - 2);
	float w = x - i;
	return lerp(table.Load(int3(i, grad_row, 0)), table.Load(int3(i + 1, grad_row, 0)), w);
}

// 塗りの色（乗算済み）。al = 形のアルファ
float4 fill_color(float4 c, float T, float al) {
	if (fill_mode == 0) return c.a > 0.0 ? c * (al / c.a) : float4(0, 0, 0, 0);
	float4 k = color;
	if (fill_mode == 2) {
		float d = max(duration, 1e-4);
		float s = sec_of(T);
		float u = 0.0;
		if (mapping == 0) u = (now_sec - s) / d;
		else if (mapping == 1) u = s / d;
		else {
			float tf = min(t_now, t_vis_max);  // 全部埋まったあとは広がりを保つ
			u = tf > t_min ? (tf - T) / (tf - t_min) : 1.0;
		}
		k = gradient_at(saturate(u));
	}
	float a = saturate(k.a) * al;
	return float4(saturate(k.rgb) * a, a);
}

// ディスプレイスの模様（値ノイズ2段、−1〜1）
float hash01(int2 p, uint s) {
	uint h = uint(p.x) * 374761393u + uint(p.y) * 668265263u + s * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	h = h ^ (h >> 16);
	return float(h) / 4294967295.0;
}
float vnoise(float2 x, uint s) {
	int2 i = int2(floor(x));
	float2 f = x - floor(x);
	float2 u = f * f * (3.0 - 2.0 * f);
	float a = hash01(i, s), b = hash01(i + int2(1, 0), s), c = hash01(i + int2(0, 1), s), d = hash01(i + int2(1, 1), s);
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}
float noise2(float2 x, uint s) {
	return (vnoise(x, s) * 0.67 + vnoise(x * 2.0 + 17.0, s + 101u) * 0.33) * 2.0 - 1.0;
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
		return float4(col, saturate(s + b));
	}
	bool never0 = a.r > 2.0;
	float T0 = (a.r + a.g / 2048.0) * t_scale;
	if (view == 1) {
		if (c.a <= 0.0) return float4(0, 0, 0, 0);
		float3 col = never0 ? float3(0.5, 0.5, 0.5) : band_color(T0 / max(t_vis_max, 1e-6));
		if (!never0 && abs(t_now - T0) * a.b < 1.0) col = float3(1, 1, 1);	// 今の先端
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

	// 塗り：ディスプレイスで読む位置をずらす
	uint uw, uh;
	src.GetDimensions(uw, uh);
	int w = int(uw), h = int(uh);
	int2 q = p.xy;
	if (displace > 0.0) {
		float2 x = (pos.xy - float2(float(w), float(h)) * 0.5) / max(displace_size, 1.0);
		float2 off = float2(noise2(x, seed), noise2(x + 53.0, seed + 7u)) * displace;
		q = clamp(int2(round(pos.xy - 0.5 + off)), int2(0, 0), int2(w - 1, h - 1));
	}
	// 形の外（A < 0.5）は、拡大するときだけ近い形のピクセルの T と色を使う
	float4 g = geom.Load(int3(q, 0));
	float sd = g.r;
	float own_a = src.Load(int3(q, 0)).a;
	if (mask != 0) own_a = own_a > 0.0 ? 1.0 : 0.0;
	int2 qs = q;
	float al = own_a;
	float e = grow;	 // 帯を太らせる量
	if (grow > 0.0 && sd > 0.0) {
		qs = clamp(q + int2(round(g.gb)), int2(0, 0), int2(w - 1, h - 1));
		float near_a = mask != 0 ? 1.0 : src.Load(int3(qs, 0)).a;
		al = max(own_a, near_a * saturate(grow - sd + 0.5));
		e = grow - sd;
	} else if (grow < 0.0) {
		al = own_a * saturate(-sd + grow + 0.5);	// 縁から削る
	}
	float4 cs = src.Load(int3(qs, 0));
	float4 as = arrival.Load(int3(qs, 0));
	if (as.r > 2.0 || al <= 0.0) return float4(0, 0, 0, 0);
	float T = (as.r + as.g / 2048.0) * t_scale;
	float F = as.b;
	float cover = band_cover(T, F, e);
	return fill_color(cs, T, al) * cover;
}
