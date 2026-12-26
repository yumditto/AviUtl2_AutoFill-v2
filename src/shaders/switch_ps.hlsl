// 絵の切りかえ（S15）：元の絵と次の絵を合わせた形を作る。塗りはこの形の上を進む
// t0 = 元の絵、t1 = 次の絵（同じ大きさに置き直した物）。どちらも乗算済み
// アルファは濃い方、色は次の絵を上に重ねた色（明るさの始点や、色の速度マップで使う）
Texture2D<float4> before : register(t0);
Texture2D<float4> after : register(t1);

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float4 a = before.Load(p), b = after.Load(p);
	float4 c = b + a * (1.0 - b.a);
	float alpha = max(a.a, b.a);
	return c.a > 0.0 ? float4(c.rgb * (alpha / c.a), alpha) : float4(0, 0, 0, 0);
}
