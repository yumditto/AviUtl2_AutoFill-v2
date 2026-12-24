// 液体のつや（S12）の1回目：丸く盛り上げた高さの傾きを出す（このあと blur_ps でならし、look_ps で光を当てる）
// 高さ = 先端・退場の先端・縁の、いちばん近い所からの距離を、丸み px の円の形にした物
// t0 = T と F、t1 = 形（R = 符号つき距離）、t2 = かたまりごとの表。出力 = RG に傾き
Texture2D<float4> arrival : register(t0);
Texture2D<float4> geom : register(t1);
Texture2D<float4> parts : register(t2);

#include "surface.hlsli"
#include "tip.hlsli"
#include "exit.hlsli"

float height_at(int2 p) {
	float4 a = arrival.Load(int3(p, 0));
	float4 g = geom.Load(int3(p, 0));
	float inside = g.a - g.r;  // 縁の A でなめらかにした距離（A は中では −1〜0 の補正）
	float shift = tip_shift(float2(p) + 0.5);
	float d = (now_t(part_of(a)) - arrival_t(a)) * a.b + shift;
	d = min(d, exit_distance(part_of(a), arrival_t(a), a.b, shift));
	float r = max(round_px, 1.0);
	float q = 1.0 - saturate(min(d, inside) / r);
	bool none = arrival_never(a) || g.r >= 0.0 || inside <= 0.0;
	return none ? 0.0 : sqrt(max(1.0 - q * q, 0.0)) * r * 0.9;
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	uint uw, uh;
	arrival.GetDimensions(uw, uh);
	int2 p = int2(pos.xy);
	int2 last = int2(int(uw) - 1, int(uh) - 1);
	float gx = height_at(int2(min(p.x + 1, last.x), p.y)) - height_at(int2(max(p.x - 1, 0), p.y));
	float gy = height_at(int2(p.x, min(p.y + 1, last.y))) - height_at(int2(p.x, max(p.y - 1, 0)));
	return float4(gx * 0.5, gy * 0.5, 0.0, 1.0);
}
