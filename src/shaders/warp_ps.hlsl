// 先端のゆがみ（S12）：塗られた直後の所を波打たせ、先端から warp_width px で落ち着かせる
// 縁のアルファまで掛けた後の絵を、ずらした位置から読む（直線でつなぐので、ゆがんだ縁もなめらか）
// t0 = 絵（乗算済み）、t1 = T と F、t2 = 形（R = 符号つき距離、G・B = 近い形へのずれ、A = 延ばした T − 近い形の T）、t3 = かたまりごとの表
Texture2D<float4> image : register(t0);
Texture2D<float4> arrival : register(t1);
Texture2D<float4> geom : register(t2);
Texture2D<float4> parts : register(t3);

#include "surface.hlsli"
#include "tip.hlsli"
#include "exit.hlsli"

float4 psmain(float4 pos : SV_Position) : SV_Target {
	uint uw, uh;
	image.GetDimensions(uw, uh);
	int2 p = int2(pos.xy);
	int2 last = int2(int(uw) - 1, int(uh) - 1);
	// 形の外は、近い形のピクセルの T を距離で延ばした値を使う（塗りの拡大と同じ）
	float4 g = geom.Load(int3(p, 0));
	float4 a = arrival.Load(int3(p, 0));
	float extra = 0.0;
	if (g.r > 0.0) {
		a = arrival.Load(int3(clamp(p + int2(round(g.gb)), int2(0, 0), last), 0));
		extra = g.a;
	}
	if (arrival_never(a)) return image.Load(int3(p, 0));
	float t = arrival_t(a) + extra;
	float d = max(now_t(part_of(a)) - t, 0.0);
	float k = 1.0 - saturate(d / max(warp_width, 1.0));
	// 退場の先端の前も、波打たせる（S16）
	float run = exit_run(part_of(a)), ahead = max(exit_distance(part_of(a), t, 1.0, 0.0), 0.0);
	k = max(k, (1.0 - saturate(ahead / max(min(warp_width, run), 1.0))) * saturate(run * 4.0 / max(warp_width, 1.0)));
	float amp = warp_amp * k * k;
	if (amp <= 0.0) return image.Load(int3(p, 0));
	float2 x = (pos.xy - float2(float(uw), float(uh)) * 0.5) / max(warp_size, 1.0);
	float2 dt = float2(0.31, 0.43) * warp_time;
	float2 s = pos.xy - 0.5 + float2(noise2(x + dt, warp_seed + 401u), noise2(x + 53.0 - dt, warp_seed + 409u)) * amp;
	int2 i = int2(floor(s));
	float2 f = s - floor(s);
	// 画像の外は透明（Load は外を0にする）
	float4 top = lerp(image.Load(int3(i, 0)), image.Load(int3(i + int2(1, 0), 0)), f.x);
	float4 bottom = lerp(image.Load(int3(i + int2(0, 1), 0)), image.Load(int3(i + int2(1, 1), 0)), f.x);
	return lerp(top, bottom, f.y);
}
