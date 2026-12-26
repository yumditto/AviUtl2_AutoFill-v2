// 塗り1つを描く（S6）と確認表示。色・帯・先端の計算は src/core/fill.cpp と同じ
// t0 = 元画像（乗算済み）
// t1 = T と F（R = hi、G = lo × 2048、B = F、A = 1 + 始点の強さ、またはかたまりの番号。src/core/half.h）
//      確認表示の速度マップ・境界とブリッジでは中身を入れ替えて送る（engine.cpp）
// t2 = 表（幅 table_n）。1行目 = 塗られた秒（R = hi、G = lo × 2048、× sec_scale）、2〜6行目 = 塗り1〜5のグラデーション
// t3 = 形（R = 符号つき距離、G・B = 外のピクセルから近い形のピクセルへのずれ。src/core/distance.h の shape_geometry。
//      A = 形の外の「延ばしたT」− 近い形のピクセルの T。src/core/arrival.h の extend_outside）
// t4 = 塗り方「レイヤー」の画像（S9。中心を合わせて等倍。使わないときは1×1の透明）
// t5 = かたまりごとの表（S12。使わないときは1×1。src/core/parts.h）
// t6 = 次の絵（絵の切りかえ。S15。使わないときは1×1）。塗り方「元画像」は、この絵の色とアルファで描く
// 出力 = この塗りだけの絵（乗算済み）。形の中は元画像のアルファを掛けずに不透明で描き、最後に final_ps で掛ける
//        （塗りを重ねたとき、縁に下の塗りの色がにじまないように）
Texture2D<float4> src : register(t0);
Texture2D<float4> arrival : register(t1);
Texture2D<float4> table : register(t2);
Texture2D<float4> geom : register(t3);
Texture2D<float4> fill_layer : register(t4);
Texture2D<float4> parts : register(t5);
Texture2D<float4> next_image : register(t6);

cbuffer Params : register(b0) {
	float t_now;	  // 今の t
	float t_scale;	  // T = (hi + lo/2048) × t_scale
	float t_vis_max;  // 見えている所の T の最大
	int view;		  // 0 = 塗り、1 = 到達時間、2 = 始点、3 = 速度マップ（B に速度マップ）、4 = 境界とブリッジ（R = 形、G = 橋）
	int antialias;	  // 1 = 先端をなめらかにする
	int fill_mode;	  // 0 = 元画像、1 = 単色、2 = グラデーション
	int mapping;	  // 0 = 軌跡、1 = 到達順、2 = フィット
	int band_count;	  // 帯の数（繰り返し）
	float4 color;	  // 単色（アルファで割っていない値、0〜1）
	float now_sec;	  // 今の秒
	float duration;	  // 持続時間（秒）
	float sec_scale;  // 表の秒に掛ける数
	float t_min;	  // 届いた所の T の最小（フィット）
	float edge_blur;  // 縁のぼかし（px）
	int table_n;	  // 表の幅
	int grad_n;		  // グラデーションの数
	int grad_row;	  // この塗りのグラデーションの行
	float grow;		  // 拡大縮小（px）
	float displace;	  // ディスプレイス（px）
	float displace_size;  // ディスプレイスの模様の大きさ（px）
	uint seed;		  // ディスプレイスのシード
	int keep_shape;	  // 1 = 形を保つ（拡大・ディスプレイスで形の外に出さない）
	float wob_amp;	  // 先端のゆらぎの強さ（px。S9）
	float wob_size;	  // ゆらぎの模様の大きさ（px）
	float wob_time;	  // ゆらぎの時間（秒 × 速さ）
	uint wob_seed;	  // ゆらぎのシード
	int tile;		  // 1 = レイヤーの画像を並べる
	int tip_pattern;  // 先端の網点（S10）：0 = 網点、1 = ディザ、2 = 線
	float line_width; // 先端の縁取り（S10）：> 0 なら帯の先端から line_width px だけを描く
	float tip_width;  // 網点にする幅（px。0 = 使わない）
	float tip_size;	  // 模様の大きさ（px）
	float tip_cos;	  // 模様の向き
	float tip_sin;
	int part_on;	  // かたまりごと（S12）：1 = 今の t と帯を表から読む
	int part_row;	  // 表の中の、この塗りの帯の最初の行
	float part_sec;	  // 表の秒に掛ける数
	float bleed;	  // 水彩のにじみ（S12。先端をずらす px）
	float bleed_size; // にじみの模様の大きさ（px）
	uint bleed_seed;
	int switch_on;	  // 1 = 絵の切りかえ（t0 は元の絵と次の絵を合わせた形）、2 = 色ごと（かたまりどうしが触れている。S16）。足した値
	float t_out;	  // 退場の先端の t（S16。−1e30 = まだ）。かたまりごとなら、帯のすぐ次の行から読む
	float4 bands[50]; // x = 帯の先端の t、y = 帯の後ろの t（なしは −1e30）
};

#include "tip.hlsli"

// このピクセルの時計。かたまりごとでなければ、cbuffer の値そのまま
struct Clock {
	int id;
	float t, sec;		 // 今の t と秒
	float t_min, t_max;	 // 見えている所の T の範囲
	float sec_k;		 // 秒の表を引くときに T に掛ける数
};
Clock clock_of(float4 a) {
	Clock c;
	c.id = part_of(a);
	c.t = t_now;
	c.sec = now_sec;
	c.t_min = t_min;
	c.t_max = t_vis_max;
	c.sec_k = 1.0;
	if (part_on != 0) {
		float4 r0 = parts.Load(int3(c.id, 0, 0));
		float4 r1 = parts.Load(int3(c.id, 1, 0));
		float4 r2 = parts.Load(int3(c.id, 2, 0));
		c.sec = part_value(r0.rg, part_sec);
		c.t = part_value(r0.ba, t_scale);
		c.t_min = part_value(r1.rg, t_scale);
		c.t_max = part_value(r1.ba, t_scale);
		c.sec_k = part_value(r2.rg, 1.0);
	}
	return c;
}
// k 本目の帯（x = 先端の t、y = 後ろの t）
float2 band_at(int k, int id) {
	float2 b = bands[k].xy;
	if (part_on != 0) {
		float4 r = parts.Load(int3(id, part_row + k, 0));
		b = float2(part_value(r.rg, t_scale), part_value(r.ba, t_scale));
	}
	return b;
}

// 10本の色の帯（赤→黄→緑→水色→青→紫）
float3 band_color(float u) {
	float b = floor(saturate(u) * 10.0) / 10.0;
	float h = b * 5.0;
	float3 c = saturate(float3(abs(h - 3.0) - 1.0, 2.0 - abs(h - 2.0), 2.0 - abs(h - 4.0)));
	return c * (((uint(saturate(u) * 10.0) & 1u) != 0u) ? 0.8 : 1.0);
}

// T → 塗られた秒（表を直線でつなぐ）
float sec_of(float T) {
	float x = saturate(T / max(t_scale, 1e-6)) * (table_n - 1);
	int i = min(int(x), table_n - 2);
	float w = x - i;
	float4 p0 = table.Load(int3(i, 0, 0));
	float4 p1 = table.Load(int3(i + 1, 0, 0));
	float s0 = (p0.r + p0.g / 2048.0) * sec_scale;
	float s1 = (p1.r + p1.g / 2048.0) * sec_scale;
	return lerp(s0, s1, w);
}

float edge_of(float px) {
	if (edge_blur > 0.0) return saturate(px / edge_blur + 0.5);
	if (antialias != 0) return saturate(px + 0.5);
	return px >= 0.0 ? 1.0 : 0.0;
}

// 先端の網点（S10）。c = 埋める割合（0〜1）、xy = 画像の中心からの位置。src/core/fill.cpp の tip_pattern_cover と同じ
float soft_of(float px) {
	if (antialias != 0) return saturate(px + 0.5);
	return px >= 0.0 ? 1.0 : 0.0;
}
float tip_cover(float c, float2 xy) {
	if (c <= 0.0) return 0.0;
	if (c >= 1.0) return 1.0;
	float size = max(tip_size, 1.0);
	if (tip_pattern == 1) {
		// 4×4 の組織的ディザ（大きさ px のマス）
		// 値はビットで出す（表を使わない）：a = x ^ y、b = y として a0 b0 a1 b1 の順に並べる
		uint cx = uint(int(floor(xy.x / size))) & 3u;
		uint cy = uint(int(floor(xy.y / size))) & 3u;
		uint a = cx ^ cy;
		uint b = ((a & 1u) << 3) | ((cy & 1u) << 2) | (a & 2u) | ((cy >> 1) & 1u);
		return c > (float(b) + 0.5) / 16.0 ? 1.0 : 0.0;
	}
	float u = (xy.x * tip_cos + xy.y * tip_sin) / size;
	float v = (-xy.x * tip_sin + xy.y * tip_cos) / size;
	float fv = v - floor(v) - 0.5;
	if (tip_pattern == 2) return soft_of((c * 0.5 - abs(fv)) * size);
	float fu = u - floor(u) - 0.5;
	float d = sqrt(fu * fu + fv * fv);
	// 円の面積が c になる半径（c ≦ π/4）。その先は角（0.7071）まで直線で広げる
	float r = c <= 0.785398 ? sqrt(c / 3.14159265) : 0.5 + (c - 0.785398) / (1.0 - 0.785398) * 0.20711;
	return soft_of((r - d) * size);
}

// 帯1本の被覆率。e は太らせる量（px）、n は先端と後ろを同じだけずらす量（ゆらぎ。px）、xy は網点の位置
float one_band(float2 band, float T, float F, float e, float n, float2 xy) {
	float d = (band.x - T) * F + e + n;
	float front = tip_width > 0.0 ? tip_cover(d / tip_width, xy) : edge_of(d);
	float back = band.y > -1e29 ? edge_of((band.y - T) * F - e + n) : 0.0;
	if (line_width > 0.0) back = edge_of(d - line_width);
	return front * (1.0 - back);
}
// 帯の被覆率（帯の和 × 退場で残っている分）
float band_cover(int id, float T, float F, float e, float n, float2 xy) {
	float c = 0.0;
	for (int k = 0; k < band_count; k++) c = max(c, one_band(band_at(k, id), T, F, e, n, xy));
	// 退場（S16）：通った所を消す。消える先端も、出るときと同じ見た目（網点・ぼかし・縁取り）にする
	float gone = t_out;
	if (part_on != 0) gone = part_value(parts.Load(int3(id, part_row + band_count, 0)).rg, t_scale);
	if (gone > -1e29) {
		float d = (gone - T) * F + n;
		if (line_width > 0.0) c = max(c, edge_of(d + line_width)) * (1.0 - edge_of(d));
		else if (tip_width > 0.0) c *= tip_cover(1.0 - d / tip_width, xy);
		else c *= 1.0 - edge_of(d);
	}
	return c;
}

// 色ごと（S16）：となりのかたまりと触れている所は、まわり3×3を混ぜて、境目のぎざぎざを消す
struct Border {
	bool on;
	float cover; // 混ぜた被覆率
	float whole; // まわりでいちばん低い被覆率（1なら、まわりが全部塗られた）
	float3 tint; // 塗られた所の、元画像の色の平均（被覆率を掛けた値）
};
Border soft_border(int2 q, int id, float2 xy) {
	Border b;
	b.on = false;
	b.cover = 0.0;
	b.whole = 1.0;
	b.tint = float3(0, 0, 0);
	int i;
	for (i = 0; i < 9; i++) {
		int3 n = int3(q + int2(int(uint(i) % 3u) - 1, int(uint(i) / 3u) - 1), 0);
		if (src.Load(n).a > 0.0 && part_of(arrival.Load(n)) != id) b.on = true;
	}
	if (b.on) {
		float all = 0.0;
		for (i = 0; i < 9; i++) {
			int2 o = int2(int(uint(i) % 3u) - 1, int(uint(i) / 3u) - 1);
			float4 a = arrival.Load(int3(q + o, 0));
			float4 c = src.Load(int3(q + o, 0));
			if (c.a > 0.0 && !arrival_never(a)) {
				float w = float((2 - abs(o.x)) * (2 - abs(o.y)));
				float cover = band_cover(part_of(a), arrival_t(a), a.b, grow, tip_shift(float2(q + o) + 0.5), xy);
				b.cover += w * cover;
				b.tint += c.rgb * (w * cover / c.a);
				b.whole = min(b.whole, cover);
				all += w;
			}
		}
		b.cover = b.cover / max(all, 1.0);
		b.tint = b.tint / max(all, 1.0);
	}
	return b;
}

float4 gradient_at(float u) {
	float x = saturate(u) * (grad_n - 1);
	int i = min(int(x), grad_n - 2);
	float w = x - i;
	return lerp(table.Load(int3(i, grad_row, 0)), table.Load(int3(i + 1, grad_row, 0)), w);
}

// 繰り返しの帯があるグラデーション（S17）：帯ごとに、色を最初から始める。新しい帯ほど上に重ねる（乗算済み）
//   軌跡：その帯が塗られてからの秒。フィット：その帯の先端から、いちばん早く塗られた所まで
float4 wave_color(Clock now, float T, float F, float n, float2 xy) {
	float4 o = float4(0, 0, 0, 0);
	bool first = true;
	float d = max(duration, 1e-4);
	float age = now.sec - sec_of(T * now.sec_k);
	float tip0 = min(now.t, now.t_max) - min(band_at(0, now.id).x, now.t_max);	// 今の先端と、1本目の帯の先端の差（開始の分）
	for (int k = 0; k < band_count; k++) {
		float2 band = band_at(k, now.id);
		if (band.x > -1e29) {
			float tf = min(band.x, now.t_max) + tip0;
			float u = mapping == 0 ? age / d - float(k) : (tf > now.t_min ? (tf - T) / (tf - now.t_min) : 1.0);
			float4 g = saturate(gradient_at(saturate(u)));
			g = float4(g.rgb * g.a, g.a);
			o = first ? g : lerp(o, g, one_band(band, T, F, grow, n, xy));
			first = false;
		}
	}
	return o;
}
// 塗りの色（乗算済み）。al = 形のアルファ、q = 読む位置、w・h = 画像の大きさ
// 途中で return すると fxc が「未初期化」と言う（X4000）ので、最後の1つだけにする
float4 fill_color(Clock now, float4 c, float T, float al, int2 q, int2 origin, int w, int h) {
	float4 o = float4(0, 0, 0, 0);
	if (fill_mode == 0) {
		// 形のアルファ（c.a）は最後に掛けるので、割っておく。絵の切りかえでは次の絵を描く（形より透明な所は、透明のまま）
		float4 k = c;
		if ((switch_on & 1) != 0) k = next_image.Load(int3(origin, 0));
		if (c.a > 0.0) o = k * (al / c.a);
	} else if (fill_mode == 3) {
		// レイヤー：中心を合わせて等倍（レイヤー始点と同じ置き方）。並べるときは繰り返す
		uint ulw, ulh;
		fill_layer.GetDimensions(ulw, ulh);
		int2 ls = int2(int(ulw), int(ulh));
		// 半分は uint のシフトで出す（int の割り算は fxc が警告→エラーにする）
		int2 lp = q + int2(int(ulw >> 1), int(ulh >> 1)) - int2(int(uint(w) >> 1), int(uint(h) >> 1));
		if (tile != 0) lp -= ls * int2(floor(float2(lp) / float2(ls)));
		if (all(lp >= 0) && all(lp < ls)) o = fill_layer.Load(int3(lp, 0)) * al;
	} else {
		float4 k = color;
		if (fill_mode == 2) {
			float d = max(duration, 1e-4);
			float s = sec_of(T * now.sec_k);
			float u = 0.0;
			if (mapping == 0) u = (now.sec - s) / d;
			else if (mapping == 1) u = s / d;
			else {
				float tf = min(now.t, now.t_max);  // 全部埋まったあとは広がりを保つ
				u = tf > now.t_min ? (tf - T) / (tf - now.t_min) : 1.0;
			}
			k = gradient_at(saturate(u));
		}
		float a = saturate(k.a) * al;
		o = float4(saturate(k.rgb) * a, a);
	}
	return o;
}

float4 psmain(float4 pos : SV_Position) : SV_Target {
	int3 p = int3(int2(pos.xy), 0);
	float4 c = src.Load(p);
	float4 a = arrival.Load(p);
	if (view == 4) {
		// 境界とブリッジ：形（境界の拡張のあと）を白、橋を水色。元画像が透明な所にも出す
		float s = saturate(a.r);
		float b = saturate(a.g - s);
		float3 col = float3(s, s, s) + b * float3(0.2, 0.8, 1.0);
		return float4(col, saturate(s + b));
	}
	bool never0 = arrival_never(a);
	float T0 = arrival_t(a);
	if (view == 1) {
		if (c.a <= 0.0) return float4(0, 0, 0, 0);
		float3 col = never0 ? float3(0.5, 0.5, 0.5) : band_color(T0 / max(t_vis_max, 1e-6));
		if (!never0 && abs(now_t(part_of(a)) - T0) * a.b < 1.0) col = float3(1, 1, 1);	// 今の先端
		return float4(col * c.a, c.a);
	}
	if (view == 2) {
		// 始点：元画像を暗い灰色にして、始点を赤で重ねる
		if (c.a <= 0.0) return float4(0, 0, 0, 0);
		float s = saturate(a.a - 1.0);
		float g = dot(c.rgb / c.a, float3(0.299, 0.587, 0.114)) * 0.35;
		return float4(lerp(float3(g, g, g), float3(1, 0, 0), s) * c.a, c.a);
	}
	if (view == 3) {
		// 速度マップ：白 = 速い（1）、黒 = 遅い（0）
		if (c.a <= 0.0) return float4(0, 0, 0, 0);
		float m = saturate(a.b);
		return float4(float3(m, m, m) * c.a, c.a);
	}

	// 塗り：ディスプレイスで読む位置をずらす（形を保つときは、形の外を読むならずらさない）
	uint uw, uh;
	src.GetDimensions(uw, uh);
	int w = int(uw), h = int(uh);
	// 形を保つ塗りは、元画像が透明な所に何も描かない（ずらした先が形の中でも、縁の外にはみ出さないように）
	if (keep_shape != 0 && c.a <= 0.0) return float4(0, 0, 0, 0);
	int2 q = p.xy;
	if (displace > 0.0) {
		float2 x = (pos.xy - float2(float(w), float(h)) * 0.5) / max(displace_size, 1.0);
		float2 off = float2(noise2(x, seed), noise2(x + 53.0, seed + 7u)) * displace;
		int2 qd = clamp(int2(round(pos.xy - 0.5 + off)), int2(0, 0), int2(w - 1, h - 1));
		if (keep_shape == 0 || src.Load(int3(qd, 0)).a > 0.0) q = qd;
	}
	// 形の距離は拡大縮小を使うときだけ送る（使わないときは1×1。S8）
	uint gw, gh;
	geom.GetDimensions(gw, gh);
	float4 g = (gw == uw && gh == uh) ? geom.Load(int3(q, 0)) : float4(0, 0, 0, 0);
	float sd = g.r;
	float al = src.Load(int3(q, 0)).a > 0.0 ? 1.0 : 0.0;	 // 形の中は不透明（アルファは最後に掛ける）
	float4 cs = src.Load(int3(q, 0));
	float4 as = arrival.Load(int3(q, 0));
	float T = arrival_t(as);
	float F = as.b;
	bool never = arrival_never(as);
	int2 origin = q;  // 色を取る所
	if (grow > 0.0 && sd > 0.0 && keep_shape == 0) {
		// 拡大：形の外は、近い形のピクセルの T を距離で延ばした値（速さ1）を使う。色は近い形のピクセルから
		int2 qs = clamp(q + int2(round(g.gb)), int2(0, 0), int2(w - 1, h - 1));
		float4 an = arrival.Load(int3(qs, 0));
		cs = src.Load(int3(qs, 0));
		origin = qs;
		never = arrival_never(an);
		T = arrival_t(an) + g.a;
		as.a = an.a;  // かたまりの番号も近い形から
		F = 1.0;
		al = saturate(grow - sd + 0.5);
	} else if (grow < 0.0) {
		al *= saturate(-sd + grow + 0.5);	 // 縁から削る
	}
	if (never || al <= 0.0 || cs.a <= 0.0) return float4(0, 0, 0, 0);
	Clock now = clock_of(as);
	float2 xy = pos.xy - float2(float(w), float(h)) * 0.5;
	float4 o = fill_color(now, cs, T, al, q, origin, w, h);
	float shift = tip_shift(float2(q) + 0.5);
	if (fill_mode == 2 && band_count > 1 && mapping != 1) o = wave_color(now, T, F, shift, xy) * al;
	float cover = band_cover(now.id, T, F, grow, shift, xy);
	if (switch_on >= 2) {
		Border b = soft_border(q, now.id, xy);
		if (b.on) {
			cover = b.cover;
			// 元画像の塗り：片側だけ塗られている間は、塗られた側の色にする（まだの色が、縁に薄く出ないように）
			if (fill_mode == 0 && switch_on == 2 && b.whole < 1.0) return float4(lerp(b.tint * al, o.rgb * cover, b.whole), o.a * cover);
		}
	}
	return o * cover;
}
