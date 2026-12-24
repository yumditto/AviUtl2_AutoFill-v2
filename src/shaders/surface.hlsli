// 塗りを重ねた後の見た目（S12）で使う定数。slope_ps・look_ps・warp_ps で同じ並び（engine.cpp の SurfaceParams）
cbuffer Params : register(b0) {
	float t_now;	  // 今の t（かたまりごとのときは表から読む）
	float t_scale;	  // T = (hi + lo/2048) × t_scale
	int part_on;	  // 1 = かたまりごとの表を使う
	float gloss;	  // つやの強さ（0〜1）
	float wob_amp;	  // 先端のゆらぎ（render_ps と同じ値）
	float wob_size;
	float wob_time;
	uint wob_seed;
	float bleed;	  // 水彩のにじみ（render_ps と同じ値）
	float bleed_size;
	uint bleed_seed;
	float water;	  // 水彩の強さ（0〜1）
	float pool;		  // たまりの幅（px）
	float mottle;	  // むら（0〜1）
	float round_px;	  // つやの丸み（px）
	float shine;	  // 光沢
	float light_x;	  // 光の来る方向（単位ベクトル。z は手前）
	float light_y;
	float light_z;
	float warp_amp;	  // ゆがみの強さ（px）
	float warp_width; // 落ち着くまでの幅（px）
	float warp_size;  // 模様の大きさ（px）
	float warp_time;
	uint warp_seed;
	float clear_amt; // 液体の透明度（0〜1。S13）
	float refract_px; // 屈折でずらす最大（px）
	int bg_on;		  // 1 = 後ろの絵（フレームバッファ）を使う
	float t_out;	  // 退場の先端の t（S16。−1e30 = まだ）。かたまりごとのときは表から読む
	float bg_xx;	  // この画像の px（中心から）→ 画面の px：(xx xy; yx yy) × 位置 ＋ (x, y)
	float bg_xy;
	float bg_yx;
	float bg_yy;
	float bg_x;
	float bg_y;
	float t_run;	  // 退場の先端が進んだ量（t。S16）。かたまりごとのときは表から読む
	float unused2;
};
