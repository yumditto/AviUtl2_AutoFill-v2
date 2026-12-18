// 診断用：入力の1行目の値を、そのまま読み戻せる形で書き出す
// 出力の1行目 = (r, g, b, 1)、2行目 = (a, 0, 0, 1)
// アルファを1にしておけば、読み戻し時の乗算済み変換の影響を受けない
Texture2D<float4> src : register(t0);

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int x = int(pos.x);
	int y = int(pos.y);
	float4 v = src.Load(int3(x, 0, 0));
	if (y == 0) return float4(v.r, v.g, v.b, 1.0);
	return float4(v.a, 0.0, 0.0, 1.0);
}
