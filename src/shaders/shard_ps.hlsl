// かけら（S15）：落ち着いたかけらはそのまま、動いているかけらは回しながら・ずらしながら描く
// t0 = 絵（乗算済み。縁のアルファも掛けた後）、t1 = 番号（R・G）、t2 = かけらの表、t3 = 動いているかけら、t4・t5 = タイル
// t6 = 形（warped のときだけ。G・B = 近い形へのずれ）。表の中身は src/core/shards.h
Texture2D<float4> image : register(t0);
Texture2D<float4> extra : register(t1);
Texture2D<float4> cells : register(t2);
Texture2D<float4> moving : register(t3);
Texture2D<float4> tiles : register(t4);
Texture2D<float4> tile_list : register(t5);
Texture2D<float4> geom : register(t6);

cbuffer Params : register(b0) {
	int glow;	// 1 = 光の絵（足し合わせる）
	int warped; // 1 = ゆがみで、絵が形の外へずれている
	int2 unused;
};

#include "tiles.hlsli"

int id_at(int2 p) {
	float4 v = extra.Load(int3(p, 0));
	return split_int(v.rg);
}

// 3x3 のやわらかい重み（f = 中心からのずれ、-0.5〜0.5）。足すとちょうど1になる
float3 soft(float f) {
	return float3(0.5 * (0.5 - f) * (0.5 - f), 0.75 - f * f, 0.5 * (0.5 + f) * (0.5 + f));
}

// 位置 s（画素の中心が整数）の、かけら id の割合。id = 0 なら、落ち着いたかけら全部の割合
// となりのかけらと足すと1になるので、元の場所に戻ったときに継ぎ目が出ない。形の外は数えない
float part_at(float2 s, int id) {
	int2 i = int2(floor(s + 0.5));
	float3 wx = soft(s.x - float(i.x)), wy = soft(s.y - float(i.y));
	float mine = 0.0, all = 0.0;
	for (int y = 0; y < 3; y++) {
		for (int x = 0; x < 3; x++) {
			int q = id_at(i + int2(x - 1, y - 1));
			float w = q > 0 ? wx[x] * wy[y] : 0.0;
			float hit = id > 0 ? (q == id ? 1.0 : 0.0) : (cells.Load(int3(table_at(q * 2), 0)).r > 1.5 ? 1.0 : 0.0);
			all += w;
			mine += w * hit;
		}
	}
	return all > 0.0 ? mine / all : 0.0;
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int2 p = int2(pos.xy);
	// かけらの外（形の外にはみ出した塗りなど）と、落ち着いたかけらはそのまま
	float4 o = image.Load(int3(p, 0));
	if (id_at(p) > 0) {
		o *= part_at(float2(p), 0);
	} else if (warped != 0) {
		// 形の外へずれた分は、いちばん近いかけらが落ち着いてから見せる
		uint uw, uh;
		image.GetDimensions(uw, uh);
		int near_id = id_at(clamp(p + int2(round(geom.Load(int3(p, 0)).gb)), int2(0, 0), int2(int(uw) - 1, int(uh) - 1)));
		if (cells.Load(int3(table_at(near_id * 2), 0)).r <= 1.5) o = float4(0, 0, 0, 0);
	}
	int2 range = tile_range(p);
	for (int k = 0; k < range.y; k++) {
		float4 m = moving.Load(int3(table_at(tile_item(range.x + k)), 0));
		int id = split_int(m.rg);
		float4 c = cells.Load(int3(table_at(id * 2), 0));
		float2 center = split_pos(cells.Load(int3(table_at(id * 2 + 1), 0)));
		// 描く位置 → 元の絵の位置（回転と拡大の逆）
		float2 d = pos.xy - center - m.ba;
		float2 s = float2(d.x * c.g + d.y * c.b, -d.x * c.b + d.y * c.g) / max(c.a, 1e-3) + center - 0.5;
		float part = part_at(s, id);
		if (part > 0.0) {
			int2 i = int2(floor(s));
			float2 f = s - floor(s);
			float4 sum = float4(0, 0, 0, 0);
			for (int q = 0; q < 4; q++) {
				int2 at = i + int2(int(uint(q) & 1u), int(uint(q) >> 1));
				float2 w = float2((uint(q) & 1u) != 0u ? f.x : 1.0 - f.x, (uint(q) >> 1) != 0u ? f.y : 1.0 - f.y);
				if (id_at(at) > 0) sum += image.Load(int3(at, 0)) * (w.x * w.y);
			}
			sum *= part * saturate(c.r);  // 飛んでくる間は、だんだん濃くなる
			// 重なっていない所は足す（となりどうしの縁で、すき間が見えない）。重なった所は上に乗せる
			o = glow != 0 ? o + sum : sum + o * (sum.a + o.a > 1.0 ? (1.0 - sum.a) / max(o.a, 1e-4) : 1.0);
		}
	}
	return o;
}
