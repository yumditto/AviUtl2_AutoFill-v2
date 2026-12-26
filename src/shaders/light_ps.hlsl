// 先端の光（S13）の1回目：光る元を描く。このあと縮小・ぼかし・筋を作り、glow_ps で塗りの上に足す
// t0 = 重ねた塗り（色を「塗りの色」にするとき）、t1 = 元画像（形）、t2 = T と F、t3 = かたまりごとの表
// 出力：RGB = 光の色 × 明るさ、A = 明るさ（芯の色を付けるのに使う。きらめきの点は1を超える）
Texture2D<float4> acc : register(t0);
Texture2D<float4> src : register(t1);
Texture2D<float4> arrival : register(t2);
Texture2D<float4> parts : register(t3);

cbuffer Params : register(b0) {
	float t_now;
	float t_scale;
	int part_on;
	int front_count;  // 先端の数
	float wob_amp;	  // 先端のゆらぎ（render_ps と同じ値）
	float wob_size;
	float wob_time;
	uint wob_seed;
	float bleed;	  // 水彩のにじみ（render_ps と同じ値）
	float bleed_size;
	uint bleed_seed;
	int tint_mode;	  // 0 = 決まった色、1 = 塗りの色
	float tint_r;	  // 光の色
	float tint_g;
	float tint_b;
	float core_px;	  // 芯の太さ
	float tail_px;	  // 尾の長さ
	float spark;	  // きらめき（0〜1）
	float spark_size;
	float spark_time;
	uint spark_seed;
	int front_row;	  // かたまりごとの表の、先端の行（front_count 行）
	int2 unused;
	float4 fronts[50]; // x = 先端の t（−1e30 = まだ無い）、y = 1 なら退場の先端（光るのは先端の前。S16）、z・w = その先端の始まりと終わりの t
};

#include "tip.hlsli"

float front_at(int k, int id) {
	float t = fronts[k].x;
	if (part_on != 0) t = part_value(parts.Load(int3(id, front_row + k, 0)).rg, t_scale);
	return t;
}
float begin_at(int k, int id) {
	float t = fronts[k].z;
	if (part_on != 0) t = part_value(parts.Load(int3(id, front_row + k, 0)).ba, t_scale);
	return t;
}

float end_at(int k, int id) {
	float t = fronts[k].w;
	if (part_on != 0) t = part_value(parts.Load(int3(id, 3, 0)).ba, t_scale);
	return t;
}

// きらめきの点：マスごとに1つ。位置・強さ・またたく速さはマスごとに決まる
float glints(float2 xy) {
	float cell = max(spark_size, 2.0) * 1.6;
	float2 x = xy / cell;
	int2 c = int2(floor(x));
	float sum = 0.0;
	for (int j = -1; j <= 1; j++) {
		for (int i = -1; i <= 1; i++) {
			int2 q = c + int2(i, j);
			float2 at = float2(q) + 0.15 + 0.7 * float2(hash01(q, spark_seed + 11u), hash01(q, spark_seed + 23u));
			float2 d = (x - at) * cell;
			float phase = hash01(q, spark_seed + 37u) * 6.2832;
			float rate = 3.0 + 6.0 * hash01(q, spark_seed + 41u);
			float on = max(sin(phase + spark_time * rate), 0.0);
			float power = hash01(q, spark_seed + 53u);
			float r = 0.7 + 0.06 * max(spark_size, 2.0) * power;
			sum += on * on * on * on * power * power * exp(-dot(d, d) / (2.0 * r * r));
		}
	}
	return sum;
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float shape = src.Load(p).a;
	float4 a = arrival.Load(p);
	float line_e = 0.0, tail_e = 0.0;
	if (shape > 0.0 && !arrival_never(a)) {
		int id = part_of(a);
		float t = arrival_t(a), shift = tip_shift(pos.xy);
		// 退場（S16）で塗りが消えた所では、出るときの先端も光らない。stay：まだ残っている塗りがある割合
		float stay = 0.0, exits = 0.0;
		int k;
		for (k = 0; k < front_count; k++) {
			if (fronts[k].y > 0.5) {
				stay = max(stay, saturate(0.5 - (front_at(k, id) - t) * a.b - shift));
				exits = 1.0;
			}
		}
		if (exits < 0.5) stay = 1.0;
		for (k = 0; k < front_count; k++) {
			// 先端から後ろへの距離（px）。前は光の元が無い
			float d = (front_at(k, id) - t) * a.b + shift;
			float on = saturate(d + 0.5) * stay;
			float grown = 1e6;
			if (fronts[k].y > 0.5) {
				// 芯と尾は、先端が進んだ分だけ伸ばす（消え始めに、急に光らないように）。終わりの2割で暗くする
				float begin = begin_at(k, id), end = end_at(k, id), now = front_at(k, id);
				grown = max((now - begin) * a.b, 0.0);
				d = -d;
				on = saturate(d + 0.5) * saturate((end - now) / max((end - begin) * 0.2, 1e-3));
			}
			float x = max(d, 0.0) / max(min(core_px, grown), 0.5);
			line_e = max(line_e, on * exp(-x * x));
			float u = saturate(1.0 - max(d, 0.0) / max(min(tail_px, grown), 1.0));
			tail_e = max(tail_e, on * u * u * u);
		}
	}
	float e = line_e + 0.28 * tail_e;
	if (spark > 0.0 && tail_e > 0.0) {
		float2 x = pos.xy / max(spark_size, 1.0);
		float2 dt = float2(0.6, -0.45) * spark_time;
		float n = saturate(noise2(x + dt, spark_seed + 101u) * 0.9 + 0.5);
		e *= lerp(1.0, 0.25 + 1.9 * n * n, spark);
		e += glints(pos.xy) * 14.0 * spark * sqrt(tail_e);
	}
	e *= shape;
	float3 tint = float3(tint_r, tint_g, tint_b);
	if (tint_mode != 0) {
		// 塗りの色：いちばん明るい成分が1になるまで明るくする（暗い色でも光る）。鮮やかさも少し上げる
		float4 c = acc.Load(p);
		float3 k = c.rgb / max(c.a, 1e-4);
		k = k / max(max(k.r, max(k.g, k.b)), 0.05);
		tint = c.a > 0.0 ? saturate(k * k * 0.6 + k * 0.4) : float3(1, 1, 1);
	}
	return float4(tint * e, e);
}
