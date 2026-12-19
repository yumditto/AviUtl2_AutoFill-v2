// 塗りを重ねる（合成モードと不透明度）。色は乗算済み。計算は src/core/fill.cpp の blend と同じ
// t0 = 今までの重ね（first = 1 のときは読まない）、t1 = この塗り
Texture2D<float4> acc : register(t0);
Texture2D<float4> layer : register(t1);

cbuffer Params : register(b0) {
	int mode;		// 0 = 通常、1 = 加算、2 = 減算、3 = 乗算、4 = スクリーン、5 = オーバーレイ、6 = 比較(明)、7 = 比較(暗)、8 = 差分、9 = シルエット、10 = ステンシル
	float opacity;	// 0〜1
	int first;		// 1 = 最初の塗り（下は透明）
	int unused;
};

float blend_channel(float cb, float cs) {
	if (mode == 1) return min(cb + cs, 1.0);
	if (mode == 2) return max(cb - cs, 0.0);
	if (mode == 3) return cb * cs;
	if (mode == 4) return cb + cs - cb * cs;
	if (mode == 5) return cb <= 0.5 ? 2.0 * cb * cs : 1.0 - 2.0 * (1.0 - cb) * (1.0 - cs);
	if (mode == 6) return max(cb, cs);
	if (mode == 7) return min(cb, cs);
	if (mode == 8) return abs(cb - cs);
	return cs;
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float4 b = first != 0 ? float4(0, 0, 0, 0) : acc.Load(p);
	float4 s0 = layer.Load(p);
	float o = saturate(opacity);
	float4 s = s0 * o;
	if (mode == 9) return b * (1.0 - s.a);
	if (mode == 10) return b * (1.0 - o + s0.a * o);
	if (mode == 0) return s + b * (1.0 - s.a);
	float3 cb = b.a > 1e-6 ? b.rgb / b.a : float3(0, 0, 0);
	float3 cs = s.a > 1e-6 ? s.rgb / s.a : float3(0, 0, 0);
	float3 bl = float3(blend_channel(cb.r, cs.r), blend_channel(cb.g, cs.g), blend_channel(cb.b, cs.b));
	float3 rgb = (1.0 - s.a) * b.rgb + (1.0 - b.a) * s.rgb + s.a * b.a * bl;
	return float4(rgb, s.a + b.a * (1.0 - s.a));
}
