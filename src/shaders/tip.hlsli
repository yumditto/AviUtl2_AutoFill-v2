// 塗りの先端に関係する、シェーダーどうしで同じ計算（render_ps・slope_ps・look_ps・warp_ps）
// 使う側で先に用意する物：
//   Texture2D<float4> parts（かたまりごとの表。src/core/parts.h。使わないときは1×1）
//   cbuffer の t_now・t_scale・part_on、ゆらぎの wob_amp・wob_size・wob_time・wob_seed、にじみの bleed・bleed_size・bleed_seed

// T（R = hi、G = lo × 2048）。届かない所は arrival_never
bool arrival_never(float4 a) { return a.r > 2.0; }
float arrival_t(float4 a) { return (a.r + a.g / 2048.0) * t_scale; }

// かたまりの番号（A に、1.0 から数えた16bit浮動小数で入っている）。使わないときは0
int part_of(float4 a) { return part_on != 0 ? int(f32tof16(max(a.a, 1.0))) - 0x3c00 : 0; }
// 表の値（hi と lo × 2048）。±50000 を超える物は「無限」
float part_value(float2 v, float scale) {
	// 途中で return すると、ループの中で fxc が「未初期化」と言う（X4000）ので、1つの式にする
	float r = (v.x + v.y / 2048.0) * scale;
	return abs(v.x) > 50000.0 ? (v.x > 0.0 ? 1e30 : -1e30) : r;
}
// このピクセルの、今の t
float now_t(int id) {
	float t = t_now;
	if (part_on != 0) t = part_value(parts.Load(int3(id, 0, 0)).ba, t_scale);
	return t;
}

// 値ノイズ（2段、−1〜1）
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

// 先端を前後にずらす量（px）。xy は画像の左上からの位置
float tip_shift(float2 xy) {
	float n = 0.0;
	if (wob_amp > 0.0) {
		// 先端のゆらぎ：2つの模様を逆向きに流して混ぜる（時間でなめらかに形が変わる）
		float2 x = xy / max(wob_size, 1.0);
		float2 dt = float2(0.37, 0.21) * wob_time;
		n += (noise2(x + dt, wob_seed + 31u) * 0.6 + noise2(x * 2.3 - dt * 1.7 + 41.0, wob_seed + 57u) * 0.4) * wob_amp;
	}
	if (bleed > 0.0) {
		// 水彩のにじみ：紙の目のような、動かない細かい模様
		float2 b = xy / max(bleed_size, 1.0);
		n += (noise2(b, bleed_seed + 211u) * 0.55 + noise2(b * 2.9 + 7.0, bleed_seed + 223u) * 0.3 + noise2(b * 8.3 + 19.0, bleed_seed + 227u) * 0.15) * bleed;
	}
	return n;
}
