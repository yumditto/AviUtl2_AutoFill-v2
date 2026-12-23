// 塗りを重ねた絵に、水彩のにじみと液体のつやを付ける（S12）。色は乗算済み
// t0 = 重ねた塗り、t1 = T と F、t2 = 形（R = 符号つき距離）、t3 = ならした傾き（つやを使わないときは1×1）、t4 = かたまりごとの表
Texture2D<float4> acc : register(t0);
Texture2D<float4> arrival : register(t1);
Texture2D<float4> geom : register(t2);
Texture2D<float4> slope : register(t3);
Texture2D<float4> parts : register(t4);

#include "surface.hlsli"
#include "tip.hlsli"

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
			float d = (now_t(part_of(a)) - arrival_t(a)) * a.b + tip_shift(pos.xy);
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
	if (gloss > 0.0) {
		float2 g = slope.Load(p).rg;
		float3 n = float3(-g.x, -g.y, 1.0) / sqrt(dot(g, g) + 1.0);
		float3 l = float3(light_x, light_y, light_z);
		float3 h = normalize(l + float3(0.0, 0.0, 1.0));
		float lit = saturate(dot(n, l));
		float spec = pow(saturate(dot(n, h)), 60.0) * shine;
		c = lerp(c, saturate(c * (0.35 + 0.8 * lit) + spec), gloss);
	}
	return float4(c * al, al);
}
