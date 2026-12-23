// 先端の光（S13）の仕上げ：塗りの絵に、芯・にじんだ光・光の筋を足す
// t0 = 塗りの絵（乗算済み。縁のアルファも掛けた後）、t1 = 光の元、t2〜t4 = ぼかした光（小さい方から）、t5 = 光の筋、t6 = 元画像
Texture2D<float4> image : register(t0);
Texture2D<float4> light : register(t1);
Texture2D<float4> near_glow : register(t2);
Texture2D<float4> mid_glow : register(t3);
Texture2D<float4> far_glow : register(t4);
Texture2D<float4> streak : register(t5);
Texture2D<float4> src : register(t6);

cbuffer Params : register(b0) {
	float core_r;	// 芯の色
	float core_g;
	float core_b;
	float strength; // 強さ（1 = 100%）
	float gain_near; // ぼかした光の、段ごとの明るさ（太さと広がりで決める）
	float gain_mid;
	float gain_far;
	float gain_streak;
	float scale_near; // 縮小の割合（1、2、4、8）
	float scale_mid;
	float scale_far;
	float scale_streak;
	float spill;	// 形の外に出す割合（0〜1）
	float3 unused;
};

float3 smooth_load(Texture2D<float4> t, float2 xy, float scale) {
	float2 s = xy / scale - 0.5;
	int2 i = int2(floor(s));
	float2 f = s - floor(s);
	float4 a = lerp(t.Load(int3(i, 0)), t.Load(int3(i + int2(1, 0), 0)), f.x);
	float4 b = lerp(t.Load(int3(i + int2(0, 1), 0)), t.Load(int3(i + int2(1, 1), 0)), f.x);
	float4 c = lerp(a, b, f.y);
	return c.rgb;
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float4 o = image.Load(p);
	// 芯は芯の色、尾は光の色（尾の明るさは 0.28 まで。light_ps.hlsl）
	float4 e = light.Load(p);
	float3 x = float3(core_r, core_g, core_b) * max(e.a - 0.28, 0.0) * 2.2 + e.rgb * 0.9;
	x += smooth_load(near_glow, pos.xy, scale_near) * gain_near;
	x += smooth_load(mid_glow, pos.xy, scale_mid) * gain_mid;
	x += smooth_load(far_glow, pos.xy, scale_far) * gain_far;
	x += smooth_load(streak, pos.xy, scale_streak) * gain_streak;
	// 明るすぎる所は、写真のようになめらかに白へ近づける
	float3 g = float3(1, 1, 1) - exp(-x * strength);
	g *= lerp(spill, 1.0, saturate(max(src.Load(p).a, o.a)));
	// 暗い背景で段々に見えないように、1段より小さい粒を足す
	float dither = frac(52.9829189 * frac(dot(floor(pos.xy), float2(0.06711056, 0.00583715)))) - 0.5;
	g = saturate(g + dither / 255.0 * saturate(g * 64.0));
	// 明るい所だけを足す（スクリーン）。透明な所では、いちばん明るい成分をアルファにする
	float ga = max(g.r, max(g.g, g.b));
	return float4(g + o.rgb * (float3(1, 1, 1) - g), ga + o.a * (1.0 - ga));
}
