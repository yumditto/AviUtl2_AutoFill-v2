// 半分の大きさにする（2×2 の平均）。先端の光を広くぼかす前に使う（S13）
Texture2D<float4> image : register(t0);

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int2 p = int2(pos.xy) * 2;
	return (image.Load(int3(p, 0)) + image.Load(int3(p + int2(1, 0), 0)) + image.Load(int3(p + int2(0, 1), 0)) + image.Load(int3(p + int2(1, 1), 0))) * 0.25;
}
