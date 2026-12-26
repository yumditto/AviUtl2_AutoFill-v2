// 仕上げ：重ねた塗りに元画像のアルファを掛け、下地（元画像に重ねる）の上に置く
// t0 = 重ねた塗り（has_fill = 0 なら読まない）、t1 = 元画像（乗算済み）、t2 = 速度マップ（A。下地が速度マップのとき）、
// t3 = 形の外に出る塗りだけを重ねた物（has_spill = 0 なら読まない）
// 塗りは形の中を不透明で描いてあるので、ここで縁のアンチエイリアス（元画像のアルファ）を掛ける。
// 縁のピクセルは、アルファの分が形の中（全部の塗り）、残りが形の外（拡大・ぼかし・ディスプレイスではみ出した塗りだけ）
Texture2D<float4> acc : register(t0);
Texture2D<float4> src : register(t1);
Texture2D<float4> speed_map : register(t2);
Texture2D<float4> spill : register(t3);

cbuffer Params : register(b0) {
	int composite;	// 0 = なし、1 = 元画像、2 = 速度マップ
	int has_fill;
	int preview;	// 1 = 元画像を薄く出す
	int has_spill;
	int output;		// 0 = 結果、1 = マスク（塗られた所を白）、2 = マスク（黒地）。S10
	int ready;		// 1 = t0 は、縁のアルファを掛けた後の絵（先端のゆがみを使ったとき。S12）
	int2 unused;
};

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float4 c = src.Load(p);
	float4 u = float4(0, 0, 0, 0);
	if (composite == 1) u = c;
	else if (composite == 2) {
		float m = saturate(speed_map.Load(p).a);
		u = float4(float3(m, m, m) * c.a, c.a);
	} else if (preview != 0) u = c * 0.25;
	float4 o = has_fill != 0 ? acc.Load(p) : float4(0, 0, 0, 0);
	if (ready == 0) {
		float a = saturate(c.a);
		o *= a;
		if (has_spill != 0) o += spill.Load(p) * (1.0 - a);
	}
	if (output == 1) return float4(o.a, o.a, o.a, o.a);	// 白（乗算済み）。下地・元画像を薄くは出さない
	if (output == 2) return float4(o.a, o.a, o.a, 1.0);
	return o + u * (1.0 - o.a);
}
