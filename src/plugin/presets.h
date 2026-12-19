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
	int blend = ui::kBlendNormal;
	double opacity = 100.0;
};

struct Preset {
	const wchar_t* name;
	int fill_count;
	double edge_blur;
	Fill fills[ui::kMaxFills];
};

// 0番は「選んでください」（何もしない）
int count();
const Preset& get(int index);

} // namespace af2::presets
