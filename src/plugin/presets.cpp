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
	// 波
	{ L"波：1本", 2, 0.0, { original(), color(0x40c0ff, 1.0, 0.0, 25.0) }, {} },
	{ L"波：3本", 2, 0.0, { original(), [] { Fill f = color(0x40c0ff, 0.6, 0.0, 30.0); f.repeat = 3; return f; }() }, {} },
	{ L"波：ぼかし", 2, 0.0,
	  { original(), [] { Fill f = color(0xffd040, 0.8, 0.0, 40.0); f.grow = 4.0; f.blur = 10.0; f.keep_shape = false; f.blend = kBlendScreen; return f; }() }, {} },
	{ L"波：ループ", 2, 0.0, { original(), color(0x40c0ff, 0.8, 0.0, 25.0) }, loop(kLoopRepeat, 2.0) },
	// ループ
	{ L"ループ：往復", 1, 1.0, { original() }, loop(kLoopPingPong, 1.5) },
	// 退場
	{ L"退場：消える", 2, 0.0, { original(), [] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.blend = kBlendSilhouette; return f; }() }, {} },
	{ L"退場：色を通して消える", 3, 0.0,
	  { original(), color(0xff8020, 1.0, 50.0, 100.0),
		[] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.blend = kBlendSilhouette; return f; }() },
	  {} },
	{ L"退場：ばらばら", 2, 0.0,
	  { original(), [] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.displace = 12.0; f.displace_size = 20.0; f.keep_shape = false; f.blend = kBlendSilhouette; return f; }() },
	  {} },
	{ L"退場：網点で消える", 2, 0.0,
	  { original(), [] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.blend = kBlendSilhouette; return f; }() }, tip(kTipDots, 80.0, 10.0) },
};

} // namespace

int count() { return static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0])); }

const Preset& get(int index) { return kPresets[std::clamp(index, 0, count() - 1)]; }

} // namespace af2::presets
