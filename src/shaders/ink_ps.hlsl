// 手描き（S15）：絵に、線の濃さを掛ける。すき間は、線が通ってからしばらくして埋まる
// t0 = 絵（乗算済み）、t1 = T、t3 = かたまりごとの表
// t2 = 線の濃さ：B = 1本目が通ったあと、A = 全部の線が通ったあと、R・G = A になる T（かけらを使うときは別の値。B と A は同じ）
Texture2D<float4> image : register(t0);
Texture2D<float4> arrival : register(t1);
Texture2D<float4> extra : register(t2);
Texture2D<float4> parts : register(t3);

cbuffer Params : register(b0) {
	float t_now;
	float t_scale;
	int part_on;
	float settle; // すき間が埋まり終わるまでの t（0 = 埋めない）
	float wob_amp;
	float wob_size;
	float wob_time;
	uint wob_seed;
	float bleed;
	float bleed_size;
	uint bleed_seed;
	int unused;
};

#include "tip.hlsli"

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float4 e = extra.Load(p);
	float4 a = arrival.Load(p);
	float ink = e.b;
	if (!arrival_never(a)) {
		float t = now_t(part_of(a));
		ink = lerp(e.b, e.a, saturate((t - arrival_t(e)) * a.b + 0.5));
		if (settle > 0.0) {
			// 紙の目とすき間が、だんだん埋まる
			float u = saturate((t - arrival_t(a)) / settle);
			ink = max(ink, u * u * (3.0 - 2.0 * u));
		}
	}
	return image.Load(p) * ink;
}
