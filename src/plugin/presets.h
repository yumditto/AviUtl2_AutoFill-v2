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
	bool keep_shape = true;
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
	// S13
	double gloss_clear = 0.0, gloss_refract = 0.0;
	double light_amount = 0.0, light_width = 3.0, light_tail = 40.0, light_spread = 40.0, light_spill = 100.0;
	int light_front = ui::kFrontNow, light_tint = ui::kTintColor;
	uint32_t light_core = 0xffffff, light_color = 0x40a0ff;
	double light_spark = 30.0, light_spark_size = 12.0, light_spark_speed = 1.0;
	double light_streak = 0.0, light_streak_length = 80.0, light_streak_angle = 0.0;
	int light_streak_lines = 1;
	// S15
	bool stroke = false;
	double stroke_width = 14.0, stroke_gap = 110.0, stroke_angle = -55.0, stroke_rough = 40.0, stroke_grain = 50.0;
	bool stroke_settle = true;
	double shard_size = 0.0, shard_width = 120.0, shard_distance = 80.0, shard_spin = 90.0, shard_vary = 50.0;
	int shard_shape = ui::kShardCrack, shard_motion = ui::kShardOpen;
	double grain_amount = 0.0, grain_size = 6.0, grain_distance = 60.0, grain_fall = 60.0, grain_life = 0.8, grain_spread = 90.0;
	int grain_kind = ui::kGrainDrop, grain_tint = ui::kGrainFill;
	// S16
	int exit_kind = ui::kExitNone, exit_ease = ui::kEaseLinear;
	double exit_length = 1.0, exit_power = 3.0;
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
