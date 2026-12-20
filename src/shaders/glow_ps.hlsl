// 先端の光（S9）：塗りの先端の後ろ「幅」px を光らせる。このあと blur_ps で広げ、composite_ps で重ねる
// t0 = 元画像（乗算済み。形の中だけ光らせる）、t1 = T と F（render_ps.hlsl と同じ）
Texture2D<float4> src : register(t0);
Texture2D<float4> arrival : register(t1);

cbuffer Params : register(b0) {
	float t_front;	  // 光らせる先端の t（塗りの1本目の帯の先端）
	float t_scale;	  // T = (hi + lo/2048) × t_scale
	float width;	  // 幅（px）
	float strength;	  // 強さ（1 = 100%）
	float4 color;	  // 色（0〜1）
	float wob_amp;	  // ゆらぎ（render_ps.hlsl と同じ）
	float wob_size;
	float wob_time;
	uint wob_seed;
	int antialias;
	int3 unused;
};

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
float wobble(float2 xy) {
	if (wob_amp <= 0.0) return 0.0;
	float2 x = xy / max(wob_size, 1.0);
	float2 dt = float2(0.37, 0.21) * wob_time;
	float n = noise2(x + dt, wob_seed + 31u) * 0.6 + noise2(x * 2.3 - dt * 1.7 + 41.0, wob_seed + 57u) * 0.4;
	return n * wob_amp;
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	if (src.Load(p).a <= 0.0) return float4(0, 0, 0, 0);
	float4 a = arrival.Load(p);
	if (a.r > 2.0) return float4(0, 0, 0, 0);	// 届かない所
	float T = (a.r + a.g / 2048.0) * t_scale;
	float px = (t_front - T) * a.b + wobble(float2(p.xy) + 0.5);	// 先端からの距離（px。後ろが正）
	float g;
	if (px < 0.0) g = antialias != 0 ? saturate(1.0 + px) : 0.0;	// 先端の前は1pxでなめらかに
	else if (width <= 0.0) g = saturate(1.0 - px);
	else {
		float u = saturate(1.0 - px / width);
		g = u * u;
	}
	float k = g * strength;
	return float4(saturate(color.rgb) * k, saturate(k));
}
