// 塗りを重ねた絵に、水彩のにじみと液体（つや・透明・屈折）を付ける（S12・S13）。色は乗算済み
// t0 = 重ねた塗り、t1 = T と F、t2 = 形（R = 符号つき距離）、t3 = ならした傾き（つやを使わないときは1×1）、t4 = かたまりごとの表、
// t5 = 後ろの絵（フレームバッファの写し。使わないときは1×1）
Texture2D<float4> acc : register(t0);
Texture2D<float4> arrival : register(t1);
Texture2D<float4> geom : register(t2);
Texture2D<float4> slope : register(t3);
Texture2D<float4> parts : register(t4);
Texture2D<float4> backdrop : register(t5);

#include "surface.hlsli"
#include "tip.hlsli"
#include "exit.hlsli"

float4 lerp4(float4 a, float4 b, float4 c, float4 d, float2 f) { return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y); }

// 重ねた塗りを、なめらかに読む（s = 画素の番号で数えた位置）
float4 acc_at(float2 s) {
	int2 i = int2(floor(s));
	return lerp4(acc.Load(int3(i, 0)), acc.Load(int3(i + int2(1, 0), 0)), acc.Load(int3(i + int2(0, 1), 0)), acc.Load(int3(i + int2(1, 1), 0)), s - floor(s));
}
// 後ろの絵を、なめらかに読む。画面の外は、端の色
float4 backdrop_at(float2 s) {
	uint bw, bh;
	backdrop.GetDimensions(bw, bh);
	int2 last = int2(int(bw) - 1, int(bh) - 1);
	int2 i = int2(floor(s));
	int2 a = clamp(i, int2(0, 0), last), b = clamp(i + int2(1, 1), int2(0, 0), last);
	return lerp4(backdrop.Load(int3(a, 0)), backdrop.Load(int3(b.x, a.y, 0)), backdrop.Load(int3(a.x, b.y, 0)), backdrop.Load(int3(b, 0)), s - floor(s));
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float4 o = acc.Load(p);
	if (o.a <= 0.0) return float4(0, 0, 0, 0);
	uint uw, uh;
	acc.GetDimensions(uw, uh);
	float3 c = o.rgb / o.a;
	float al = o.a;
	if (water > 0.0) {
		float4 a = arrival.Load(p);
		// 先端のたまり：先端で1、たまりの幅の2.5倍で0
		float tip = 0.0;
		if (!arrival_never(a)) {
			float shift = tip_shift(pos.xy);
			float d = (now_t(part_of(a)) - arrival_t(a)) * a.b + shift;
			d = min(max(d, 0.0), max(exit_distance(part_of(a), arrival_t(a), a.b, shift), 0.0));
			float k = 1.0 - saturate(d / (pool * 2.5));
			tip = k * k;
		}
		// 縁のたまり：縁で1、内側へ薄くなる
		float4 g = geom.Load(p);
		float edge = exp(-max(g.r < 0.0 ? g.a - g.r : 0.0, 0.0) / (pool * 0.3));
		float2 x = (pos.xy - float2(float(uw), float(uh)) * 0.5) / max(bleed_size, 1.0);
		float m = noise2(x + 71.0, bleed_seed + 307u) * 0.34 + noise2(x * 4.1 + 13.0, bleed_seed + 311u) * 0.16;
		float dens = 0.55 + 0.42 * tip + 0.40 * edge + mottle * m;
		al *= lerp(1.0, saturate(dens), water);
		// 1より濃い分は、色を暗くする（絵の具がたまった所）
		c *= lerp(1.0, 1.0 - 0.45 * saturate(dens - 0.85), water);
	}
	if (gloss <= 0.0) return float4(c * al, al);

	float2 g = slope.Load(p).rg;
	float3 n = float3(-g.x, -g.y, 1.0) / sqrt(dot(g, g) + 1.0);
	float3 l = float3(light_x, light_y, light_z);
	float3 h = normalize(l + float3(0.0, 0.0, 1.0));
	float lit = saturate(dot(n, l));
	float spec = pow(saturate(dot(n, h)), 60.0) * shine;
	// 屈折：丸いレンズのように、傾いた所ほど内側の絵が見える
	float2 bend = float2(-n.x, -n.y) * refract_px * gloss;
	if (refract_px != 0.0) {
		float4 r = acc_at(pos.xy - 0.5 + bend);
		if (r.a > 0.5) c = lerp(c, r.rgb / r.a, saturate(r.a * 2.0 - 1.0));
	}
	float3 body = lerp(c, saturate(c * (0.35 + 0.8 * lit) + spec), gloss);
	// 透明：真ん中ほど透け、縁（面が横を向いた所）は色が残る
	float side = 1.0 - n.z;
	float through = clear_amt * gloss * saturate(1.0 - side * side * 1.6);
	float keep = al * (1.0 - through);
	float3 rgb = body * keep;
	float a = keep;
	if (through > 0.0) {
		// 光の反対側に、通り抜けた光が集まる
		float gather = saturate(-(n.x * l.x + n.y * l.y) * 1.5);
		float light = al * through * gather * gather * 0.30 * shine;
		if (bg_on != 0) {
			// 後ろの絵を、ずらして描く。色ガラスのように液体の色を付ける（透明なほど薄く）
			float2 q = pos.xy + bend - float2(float(uw), float(uh)) * 0.5;
			float2 at = float2(bg_xx * q.x + bg_xy * q.y, bg_yx * q.x + bg_yy * q.y) + float2(bg_x, bg_y) - 0.5;
			float3 stain = c / max(max(c.r, max(c.g, c.b)), 0.05);
			float4 b = backdrop_at(at) * (al * through);
			rgb += b.rgb * lerp(float3(1, 1, 1), stain, 0.6 - 0.42 * clear_amt);
			a += b.a;
		}
		rgb = rgb + light * (1.0 - rgb);
		a = a + light * (1.0 - a);
	}
	// つやの光は、透けた所でも同じように見える
	float s = saturate(spec * gloss) * al * through;
	rgb = rgb * (1.0 - s) + s;
	a = a * (1.0 - s) + s;
	return float4(rgb, a);
}
