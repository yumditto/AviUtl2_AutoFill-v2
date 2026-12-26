#include "presets.h"

#include <algorithm>

namespace af2::presets {

namespace {

using namespace ui;

Fill original() {
	Fill f;
	f.mode = kFillOriginal;
	return f;
}
Fill color(uint32_t rgb, double duration, double start, double end) {
	Fill f;
	f.mode = kFillColor;
	f.color = rgb;
	f.duration = duration;
	f.start = start;
	f.end = end;
	return f;
}

Look wobble(double amount, double size, double speed) {
	Look l;
	l.wobble_amount = amount;
	l.wobble_size = size;
	l.wobble_speed = speed;
	return l;
}
Look tip(int pattern, double width, double size) {
	Look l;
	l.tip_pattern = pattern;
	l.tip_width = width;
	l.tip_size = size;
	return l;
}
Look outline(double width, double inner) {
	Look l;
	l.outline_first = true;
	l.outline_width = width;
	l.outline_inner = inner;
	return l;
}
Look line(double width, uint32_t rgb, double glow) {
	Look l;
	l.line_width = width;
	l.line_color = rgb;
	l.line_glow = glow;
	return l;
}
Look loop(int mode, double period) {
	Look l;
	l.loop = mode;
	l.loop_period = period;
	return l;
}

Look warp(double amount, double width, double size) {
	Look l;
	l.warp_amount = amount;
	l.warp_width = width;
	l.warp_size = size;
	return l;
}
Look water(double amount, double bleed, double pool) {
	Look l;
	l.water_amount = amount;
	l.water_bleed = bleed;
	l.water_pool = pool;
	return l;
}
// 液体：先端がゆっくりゆれて、丸く光る
Look liquid(double round) {
	Look l;
	l.gloss_amount = 100.0;
	l.gloss_round = round;
	l.wobble_amount = 5.0;
	l.wobble_size = 45.0;
	l.wobble_speed = 1.2;
	l.warp_amount = 6.0;
	l.warp_width = 60.0;
	l.warp_size = 40.0;
	return l;
}

// 透明な水：後ろが透けて、曲がって見える
Look clear_water() {
	Look l = liquid(16.0);
	l.gloss_clear = 85.0;
	l.gloss_refract = 20.0;
	return l;
}
Look light(double width, uint32_t rgb, double tail, double spread) {
	Look l;
	l.light_amount = 100.0;
	l.light_width = width;
	l.light_color = rgb;
	l.light_tail = tail;
	l.light_spread = spread;
	return l;
}
// 金色のきらめき：光の粒と、斜めの光の筋
Look sparkle() {
	Look l = light(2.5, 0xffb030, 120.0, 40.0);
	l.light_spark = 100.0;
	l.light_streak = 80.0;
	l.light_streak_lines = 2;
	l.light_streak_angle = 45.0;
	return l;
}
// 輪郭を先に進む光
Look outline_light() {
	Look l = outline(4.0, 100.0);
	l.light_amount = 250.0;
	l.light_width = 4.0;
	l.light_tail = 60.0;
	l.light_spark = 0.0;
	return l;
}

// クレヨン：ジグザグに塗ってから、すき間が埋まる
Look crayon() {
	Look l;
	l.stroke = true;
	return l;
}
Look shards(int shape, double size, double width) {
	Look l;
	l.shard_shape = shape;
	l.shard_size = size;
	l.shard_width = width;
	return l;
}
// 六角形：順番に、回らずに開く
Look hexagons() {
	Look l = shards(kShardHex, 30.0, 140.0);
	l.shard_spin = 0.0;
	l.shard_vary = 20.0;
	return l;
}
// 飛んでくるかけら
Look flying_shards() {
	Look l = shards(kShardCrack, 36.0, 220.0);
	l.shard_motion = kShardFly;
	l.shard_distance = 120.0;
	l.shard_spin = 180.0;
	return l;
}
Look grains(int kind, double amount, double size) {
	Look l;
	l.grain_kind = kind;
	l.grain_amount = amount;
	l.grain_size = size;
	return l;
}
// 火花：先端が光って、火花が散る
Look sparks() {
	Look l = light(2.0, 0xff8020, 30.0, 30.0);
	l.grain_kind = kGrainSpark;
	l.grain_amount = 60.0;
	l.grain_size = 9.0;
	l.grain_distance = 90.0;
	l.grain_life = 0.6;
	return l;
}
// 紙ふぶき：いろいろな色の紙が、ゆっくり落ちる
Look confetti() {
	Look l = grains(kGrainPaper, 50.0, 12.0);
	l.grain_distance = 90.0;
	l.grain_fall = 140.0;
	l.grain_life = 1.5;
	l.grain_spread = 180.0;
	l.grain_tint = kGrainMix;
	return l;
}

// S17
// 帯：塗りが通った後に、決まった幅だけ残る色
Fill band(uint32_t rgb, double duration, double start, double end, double grow = 0.0, double blur = 0.0, int blend = kBlendNormal) {
	Fill f = color(rgb, duration, start, end);
	f.grow = grow;
	f.blur = blur;
	f.keep_shape = grow <= 0.0 && blur <= 0.0;
	f.blend = blend;
	return f;
}
Fill late(double duration, double start) {
	Fill f = original();
	f.duration = duration;
	f.start = start;
	return f;
}
Fill erase(double duration, double start, double displace = 0.0, double size = 50.0) {
	Fill f = color(0xffffff, duration, start, 0.0);
	f.blend = kBlendSilhouette;
	f.displace = displace;
	f.displace_size = size;
	return f;
}
// 四角いタイル：回らずに、そろって開く
Look tiles() {
	Look l = shards(kShardSquare, 26.0, 160.0);
	l.shard_spin = 0.0;
	l.shard_vary = 10.0;
	return l;
}
// 三角：飛ばずに、大きく回りながら開く
Look triangles() {
	Look l = shards(kShardTriangle, 34.0, 180.0);
	l.shard_spin = 160.0;
	l.shard_vary = 60.0;
	return l;
}
Look fire() {
	Look l = wobble(14.0, 22.0, 2.5);
	l.grain_kind = kGrainSpark;
	l.grain_amount = 35.0;
	l.grain_size = 6.0;
	l.grain_distance = 70.0;
	l.grain_fall = -90.0;  // 火の粉は上へ
	return l;
}
// 電気：細かく速くゆれる、青白い光
Look electric() {
	Look l = light(2.0, 0x70a0ff, 16.0, 60.0);
	l.light_amount = 180.0;
	l.light_spark = 100.0;
	l.light_spark_size = 8.0;
	l.light_spark_speed = 6.0;
	l.wobble_amount = 16.0;
	l.wobble_size = 12.0;
	l.wobble_speed = 6.0;
	return l;
}
// ネオン：輪郭の線が先に走って、中は半分遅れて付いてくる
Look neon() {
	Look l = outline(5.0, 50.0);
	l.line_width = 5.0;
	l.line_color = 0xff40c0;
	l.line_glow = 18.0;
	return l;
}
// 墨：大きくにじんで、縁に濃くたまる
Look sumi() {
	Look l = water(100.0, 22.0, 16.0);
	l.water_mottle = 85.0;
	l.water_size = 70.0;
	l.wobble_amount = 8.0;
	l.wobble_size = 50.0;
	l.wobble_speed = 0.6;
	return l;
}
Look loop_light() {
	Look l = light(4.0, 0xff50a0, 90.0, 50.0);
	l.loop = kLoopPingPong;
	l.loop_period = 1.6;
	return l;
}

// 出て消える（S16）：クリップの終わりに合わせて退場する
Look leaves(Look l, int kind, double length, int ease = kEaseLinear, double power = 2.0) {
	l.exit_kind = kind;
	l.exit_length = length;
	l.exit_ease = ease;
	l.exit_power = power;
	return l;
}

// 値はテスト画像（文字・図形）を見て自作。帯の幅は持続時間に対する %
const Preset kPresets[] = {
	{ L"（選んでください）", 0, 0.0, {}, {} },
	// 出現
	{ L"出現：なめらか", 1, 12.0, { original() }, {} },
	{ L"出現：光る先端", 1, 0.0, { original() }, light(3.0, 0x40a0ff, 40.0, 40.0) },
	{ L"出現：きらめき", 1, 0.0, { original() }, sparkle() },
	{ L"出現：色から元へ", 2, 0.0, { original(), color(0x40c0ff, 0.6, 0.0, 100.0) }, {} },
	{ L"出現：インク", 1, 1.5, { original() }, wobble(6.0, 40.0, 0.8) },
	{ L"出現：網点", 1, 0.0, { original() }, tip(kTipDots, 80.0, 10.0) },
	{ L"出現：ディザ", 1, 0.0, { original() }, tip(kTipDither, 60.0, 4.0) },
	{ L"出現：輪郭から", 1, 0.0, { original() }, outline(4.0, 100.0) },
	{ L"出現：輪郭が光る", 1, 0.0, { original() }, outline_light() },
	{ L"出現：縁取り", 1, 0.0, { original() }, line(4.0, 0xff9020, 0.0) },
	{ L"出現：光る縁取り", 1, 0.0, { original() }, line(3.0, 0x40d0ff, 12.0) },
	{ L"出現：ゆがみ", 1, 0.0, { original() }, warp(24.0, 120.0, 30.0) },
	{ L"出現：水彩", 1, 0.0, { original() }, water(100.0, 8.0, 8.0) },
	{ L"出現：液体", 1, 0.0, { original() }, liquid(13.0) },
	{ L"出現：透明な水", 1, 0.0, { original() }, clear_water() },
	{ L"出現：クレヨン", 1, 0.0, { original() }, crayon() },
	{ L"出現：割れ目が開く", 1, 0.0, { original() }, shards(kShardCrack, 40.0, 120.0) },
	{ L"出現：六角形", 1, 0.0, { original() }, hexagons() },
	{ L"出現：かけらが集まる", 1, 0.0, { original() }, flying_shards() },
	{ L"出現：しぶき", 1, 0.0, { original() }, grains(kGrainDrop, 60.0, 8.0) },
	{ L"出現：火花", 1, 0.0, { original() }, sparks() },
	{ L"出現：紙ふぶき", 1, 0.0, { original() }, confetti() },
	{ L"出現：斜線", 1, 0.0, { original() }, tip(kTipLines, 90.0, 9.0) },
	{ L"出現：タイル", 1, 0.0, { original() }, tiles() },
	{ L"出現：三角", 1, 0.0, { original() }, triangles() },
	{ L"出現：炎", 4, 1.0, { color(0xfff0a0, 0.5, 0.0, 0.0), color(0xffb020, 0.5, 12.0, 0.0), color(0xe03810, 0.5, 32.0, 0.0), late(0.5, 60.0) }, fire() },
	{ L"出現：電気", 1, 0.0, { original() }, electric() },
	{ L"出現：ネオン", 1, 0.0, { original() }, neon() },
	{ L"出現：墨", 2, 1.0, { color(0x202329, 1.0, 0.0, 0.0), late(1.0, 70.0) }, sumi() },
	{ L"出現：虹の帯", 5, 0.0,
	  { color(0xff5050, 0.7, 0.0, 0.0), color(0xffc030, 0.7, 18.0, 0.0), color(0x40d080, 0.7, 36.0, 0.0), color(0x4080ff, 0.7, 54.0, 0.0), late(0.7, 72.0) }, {} },
	// 波
	{ L"波：1本", 2, 0.0, { original(), color(0x40c0ff, 1.0, 0.0, 25.0) }, {} },
	{ L"波：3本", 2, 0.0, { original(), [] { Fill f = color(0x40c0ff, 0.6, 0.0, 30.0); f.repeat = 3; return f; }() }, {} },
	{ L"波：ぼかし", 2, 0.0,
	  { original(), [] { Fill f = color(0xffd040, 0.8, 0.0, 40.0); f.grow = 4.0; f.blur = 10.0; f.keep_shape = false; f.blend = kBlendScreen; return f; }() }, {} },
	{ L"波：ループ", 2, 0.0, { original(), color(0x40c0ff, 0.8, 0.0, 25.0) }, loop(kLoopRepeat, 2.0) },
	{ L"波：虹", 5, 0.0,
	  { original(), band(0xff5050, 0.7, 0.0, 15.0), band(0xffc030, 0.7, 15.0, 30.0), band(0x40d080, 0.7, 30.0, 45.0), band(0x4080ff, 0.7, 45.0, 60.0) }, {} },
	{ L"波：ネオン", 3, 0.0,
	  { original(), band(0xff30b0, 0.8, 0.0, 45.0, 6.0, 14.0, kBlendAdd), band(0xffd0f0, 0.8, 10.0, 28.0, 0.0, 2.0, kBlendScreen) }, loop(kLoopRepeat, 2.0) },
	{ L"波：水面", 2, 0.0,
	  { original(), [] { Fill f = band(0xa0e8ff, 0.4, 0.0, 45.0, 0.0, 0.0, kBlendOverlay); f.repeat = 5; f.displace = 10.0; f.displace_size = 40.0; return f; }() },
	  wobble(6.0, 60.0, 0.8) },
	// ループ
	{ L"ループ：往復", 1, 1.0, { original() }, loop(kLoopPingPong, 1.5) },
	{ L"ループ：光が往復", 1, 0.0, { original() }, loop_light() },
	// 退場
	{ L"退場：消える", 2, 0.0, { original(), [] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.blend = kBlendSilhouette; return f; }() }, {} },
	{ L"退場：色を通して消える", 3, 0.0,
	  { original(), color(0xff8020, 1.0, 50.0, 100.0),
		[] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.blend = kBlendSilhouette; return f; }() },
	  {} },
	{ L"退場：ばらばら", 2, 0.0,
	  { original(), [] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.displace = 12.0; f.displace_size = 20.0; f.blend = kBlendSilhouette; return f; }() },
	  {} },
	{ L"退場：網点で消える", 2, 0.0,
	  { original(), [] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.blend = kBlendSilhouette; return f; }() }, tip(kTipDots, 80.0, 10.0) },
	{ L"退場：燃えて消える", 4, 0.0, { original(), color(0xffd050, 0.6, 60.0, 0.0), color(0xe04010, 0.6, 78.0, 0.0), erase(0.6, 110.0, 8.0, 18.0) }, fire() },
	{ L"退場：にじんで消える", 2, 60.0, { original(), erase(1.0, 100.0) }, wobble(10.0, 40.0, 0.8) },
	// 出て消える
	{ L"出て消える：なめらか", 1, 12.0, { original() }, leaves({}, kExitFollow, 1.0) },
	{ L"出て消える：巻き戻し", 1, 0.0, { original() }, leaves(line(4.0, 0xff9020, 0.0), kExitRewind, 0.8, kEaseIn) },
	{ L"出て消える：光る先端", 1, 0.0, { original() }, leaves(light(3.0, 0x40a0ff, 40.0, 40.0), kExitFollow, 1.0) },
	{ L"出て消える：網点", 1, 0.0, { original() }, leaves(tip(kTipDots, 80.0, 10.0), kExitFollow, 1.0) },
	{ L"出て消える：色の帯", 3, 0.0, { color(0xff5060, 0.6, 0.0, 0.0), color(0xffc040, 0.6, 20.0, 0.0), [] { Fill f = original(); f.duration = 0.6; f.start = 40.0; return f; }() },
	  leaves({}, kExitFollow, 0.8) },
	{ L"出て消える：かけら", 1, 0.0, { original() }, leaves(flying_shards(), kExitFollow, 1.2) },
	{ L"出て消える：紙ふぶき", 1, 0.0, { original() }, leaves(confetti(), kExitFollow, 1.0) },
	{ L"出て消える：タイル", 1, 0.0, { original() }, leaves(tiles(), kExitFollow, 1.0) },
	{ L"出て消える：ネオン", 1, 0.0, { original() }, leaves(neon(), kExitFollow, 1.0) },
	{ L"出て消える：液体", 1, 0.0, { original() }, leaves(liquid(13.0), kExitRewind, 1.0, kEaseInOut) },
};

} // namespace

int count() { return static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0])); }

const Preset& get(int index) { return kPresets[std::clamp(index, 0, count() - 1)]; }

} // namespace af2::presets
