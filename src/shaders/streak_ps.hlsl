// 光の筋（S13）：明るい所（きらめきの点と先端の芯）から、決まった向きに光を伸ばす
// t0 = 縮小した光の元。片側48個を、だんだん弱くしながら足す
Texture2D<float4> image : register(t0);

cbuffer Params : register(b0) {
	float len;	  // 片側の長さ（この画像の px）
	float angle;  // 1本目の向き（ラジアン）
	int lines;	  // 線の数（1 = 両側に2本、2 = 4本、3 = 6本）
	int unused;
};

// 1を超える明るさ（きらめきの点）を主に使う
float3 bright(float2 at) {
	float2 s = at - 0.5;
	int2 i = int2(floor(s));
	float2 f = s - floor(s);
	float4 a = lerp(image.Load(int3(i, 0)), image.Load(int3(i + int2(1, 0), 0)), f.x);
	float4 b = lerp(image.Load(int3(i + int2(0, 1), 0)), image.Load(int3(i + int2(1, 1), 0)), f.x);
	float4 c = lerp(a, b, f.y);
	return c.rgb * (max(c.a - 0.7, 0.0) + 0.04) / max(c.a, 0.05);
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	const int kTaps = 48;
	float stride = max(len / float(kTaps), 0.5);
	float3 sum = float3(0, 0, 0);
	for (int j = 0; j < lines; j++) {
		float th = angle + 3.14159265 * float(j) / float(max(lines, 1));
		float2 dir = float2(cos(th), sin(th));
		for (int i = -kTaps; i <= kTaps; i++) {
			float x = float(i) * stride;
			float u = saturate(1.0 - abs(x) / max(len, 1.0));
			sum += bright(pos.xy + dir * x) * (u * u * u);
		}
	}
	return float4(sum * stride, 1.0);
}
