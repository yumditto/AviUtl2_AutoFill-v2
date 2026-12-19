// 仕上げ：下地（元画像に重ねる）の上に、重ねた塗りを置く
// t0 = 重ねた塗り（has_fill = 0 なら読まない）、t1 = 元画像（乗算済み）、t2 = T（A = 速度マップ。下地が速度マップのとき）
Texture2D<float4> acc : register(t0);
Texture2D<float4> src : register(t1);
Texture2D<float4> arrival : register(t2);

cbuffer Params : register(b0) {
	int composite;	// 0 = なし、1 = 元画像、2 = 速度マップ
	int has_fill;
	int preview;	// 1 = 元画像を薄く出す
	int unused;
};

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float4 c = src.Load(p);
	float4 u = float4(0, 0, 0, 0);
	if (composite == 1) u = c;
	else if (composite == 2) {
		float m = saturate(arrival.Load(p).a);
		u = float4(float3(m, m, m) * c.a, c.a);
	} else if (preview != 0) u = c * 0.25;
	float4 o = has_fill != 0 ? acc.Load(p) : float4(0, 0, 0, 0);
	return o + u * (1.0 - o.a);
}
