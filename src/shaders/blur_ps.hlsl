// 塗りのぼかし（ガウス、縦か横の1回分）。色は乗算済み
// t0 = 塗りの絵、t1 = 元画像（形を保つときに使う）
// 形を保つときは、形の中の画素だけで平均し、形の外は透明にする（先端だけがぼけ、輪郭は残る）
Texture2D<float4> layer : register(t0);
Texture2D<float4> src : register(t1);

cbuffer Params : register(b0) {
	int2 dir;	  // (1,0) = 横、(0,1) = 縦
	float sigma;  // 標準偏差（px）
	float stride; // 読む間隔（px）。大きいぼかしは間引く
	int taps;	  // 片側の数
	int keep_shape;
	int2 unused;
};

float4 psmain(float4 pos : SV_Position) : SV_Target {
	uint uw, uh;
	layer.GetDimensions(uw, uh);
	int w = int(uw), h = int(uh);
	int2 p = int2(pos.xy);
	if (keep_shape != 0 && src.Load(int3(p, 0)).a <= 0.0) return float4(0, 0, 0, 0);
	float4 sum = float4(0, 0, 0, 0);
	float wsum = 0.0;
	for (int i = -taps; i <= taps; i++) {
		float x = i * stride;
		float k = exp(-x * x / (2.0 * sigma * sigma));
		int2 q = clamp(p + dir * int(round(x)), int2(0, 0), int2(w - 1, h - 1));
		// 画像の外は透明として扱う
		bool inside = all(p + dir * int(round(x)) == q);
		if (keep_shape != 0) {
			if (inside && src.Load(int3(q, 0)).a > 0.0) {
				sum += layer.Load(int3(q, 0)) * k;
				wsum += k;
			}
		} else {
			sum += inside ? layer.Load(int3(q, 0)) * k : float4(0, 0, 0, 0);
			wsum += k;
		}
	}
	return sum / max(wsum, 1e-6);
}
