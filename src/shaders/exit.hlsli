// 退場の先端までの距離（S16。px。まだ残っている所が正）。退場が始まっていなければ大きい値
// 使う側で先に、t_out（surface.hlsli）と tip.hlsli を用意する。t = このピクセルの T、f = F、shift = 先端をずらす量
float exit_distance(int id, float t, float f, float shift) {
	float gone = t_out;
	if (part_on != 0) gone = part_value(parts.Load(int3(id, 2, 0)).ba, t_scale);
	return gone > -1e29 ? (t - gone) * f - shift : 1e30;
}
// 退場の先端が、始まりから進んだ量（t）。先端の前の飾りを、進んだ分だけ伸ばすのに使う（消え始めに、急に出ないように）
float exit_run(int id) {
	float run = t_run;
	if (part_on != 0) run = part_value(parts.Load(int3(id, 3, 0)).rg, t_scale);
	return run;
}
