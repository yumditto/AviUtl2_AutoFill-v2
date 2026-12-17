// 余白の拡張：元画像を、余白つきの大きさの中央へ置く
// t0 = 元画像、出力 = 余白つきの "object"
Texture2D<float4> src : register(t0);

cbuffer Params : register(b0) {
	int2 offset;	// 余白（左上）
	int2 src_size;	// 元画像の大きさ
};

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int2 p = int2(pos.xy) - offset;
	if (any(p < 0) || any(p >= src_size)) return float4(0, 0, 0, 0);
	return src.Load(int3(p, 0));
}
