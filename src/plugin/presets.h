// プリセット（自作の値。AutoFillのプリセットの数値は使っていない）
#pragma once
#include <cstdint>

#include "items.h"

namespace af2::presets {

struct Fill {
	int mode = ui::kFillColor;
	uint32_t color = 0xffffff;	// 0xRRGGBB
	double duration = 1.0, start = 0.0, end = 0.0;
	int repeat = 1;
	double grow = 0.0, blur = 0.0, displace = 0.0, displace_size = 50.0;
	bool keep_shape = false;
	int blend = ui::kBlendNormal;
	double opacity = 100.0;
};

// 塗り以外にプリセットが書く物（S10）。書かない物は初期値に戻す（前のプリセットの値を残さない）
struct Look {
	double wobble_amount = 0.0, wobble_size = 30.0, wobble_speed = 1.0;
	double tip_width = 0.0, tip_size = 10.0, tip_angle = 45.0;
	int tip_pattern = ui::kTipDots;
	bool outline_first = false;
	double outline_width = 6.0, outline_inner = 100.0;
	int loop = ui::kLoopNone;
	double loop_period = 2.0;
	double line_width = 0.0, line_glow = 0.0, line_opacity = 100.0;
	uint32_t line_color = 0xffffff;
	// S12
	double warp_amount = 0.0, warp_width = 120.0, warp_size = 30.0, warp_speed = 1.0;
	double water_amount = 0.0, water_bleed = 8.0, water_pool = 8.0, water_mottle = 50.0, water_size = 40.0;
	double gloss_amount = 0.0, gloss_round = 13.0, gloss_angle = -127.0, gloss_shine = 95.0;
};

struct Preset {
	const wchar_t* name;
	int fill_count;
	double edge_blur;
	Fill fills[ui::kMaxFills];
	Look look;
};

// 0番は「選んでください」（何もしない）
int count();
const Preset& get(int index);

} // namespace af2::presets
