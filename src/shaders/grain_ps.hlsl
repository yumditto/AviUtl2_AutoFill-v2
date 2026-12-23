// 先端の粒（S15）：しずく・火花・紙ふぶきを、仕上げた絵の上に描く
// t0 = 仕上げた絵（乗算済み）、t1 = 重ねた塗り（色を取る）、t2 = 元画像、t3 = 粒の表、t4・t5 = タイル
// 表の中身は src/core/grains.h
Texture2D<float4> image : register(t0);
Texture2D<float4> acc : register(t1);
Texture2D<float4> src : register(t2);
Texture2D<float4> grains : register(t3);
Texture2D<float4> tiles : register(t4);
Texture2D<float4> tile_list : register(t5);

cbuffer Params : register(b0) {
	int kind;	  // 0 = しずく、1 = 火花、2 = 紙ふぶき
	int has_acc;  // 1 = t1 を使う
	int2 unused;
};

#include "tiles.hlsli"

float3 color_from(float2 at) {
	int3 p = int3(int2(at), 0);
	float4 c = has_acc != 0 ? acc.Load(p) : float4(0, 0, 0, 0);
	if (c.a < 0.1) c = src.Load(p);
	return c.a > 0.0 ? saturate(c.rgb / c.a) : float3(1, 1, 1);
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int2 p = int2(pos.xy);
	float4 o = image.Load(int3(p, 0));
	int2 range = tile_range(p);
	for (int k = 0; k < range.y; k++) {
		int at = tile_item(range.x + k) * 4;
		float2 d = pos.xy - split_pos(grains.Load(int3(table_at(at), 0)));
		float4 g = grains.Load(int3(table_at(at + 1), 0));
		float len = max(length(g.rg), 1e-3), thick = max(g.b, 1e-3);
		float2 dir = g.rg / len;
		float along = dot(d, dir), across = -d.x * dir.y + d.y * dir.x;
		float cover = 0.0, hot = 0.0;
		if (kind == 2) {
			cover = saturate(len - abs(along) + 0.5) * saturate(thick - abs(across) + 0.5) * min(thick * 2.0, 1.0);
		} else if (kind == 1) {
			// 前が太く、後ろへ細くなる線。真ん中は白く光る
			float u = saturate(along / (2.0 * len) + 0.5);
			float r = thick * (0.25 + 0.75 * u);
			cover = saturate(r - abs(across) + 0.5) * saturate(len - abs(along) + 0.5) * (0.2 + 0.8 * u);
			hot = saturate(1.0 - abs(across) / max(r, 0.5)) * u;
		} else {
			float e = length(float2(along / len, across / thick));
			cover = saturate((1.0 - e) * min(len, thick) + 0.5);
		}
		cover *= g.a;
		if (cover > 0.002) {
			float4 c = grains.Load(int3(table_at(at + 3), 0));
			float3 rgb = c.rgb;
			if (c.a > 0.5) rgb *= color_from(split_pos(grains.Load(int3(table_at(at + 2), 0))));
			if (kind == 1) {
				// 火花は光なので、足す（明るい方の成分をアルファにする）
				float3 e = saturate(lerp(rgb * 1.2, float3(1, 1, 1), hot * 0.6)) * cover;
				float ea = max(e.r, max(e.g, e.b));
				o = float4(e + o.rgb * (float3(1, 1, 1) - e), ea + o.a * (1.0 - ea));
			} else {
				o = float4(saturate(rgb) * cover + o.rgb * (1.0 - cover), cover + o.a * (1.0 - cover));
			}
		}
	}
	return o;
}
