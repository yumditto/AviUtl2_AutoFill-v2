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
	f.color = rgb;
	f.duration = duration;
	f.start = start;
	f.end = end;
	return f;
}

const Preset kPresets[] = {
	{ L"（選んでください）", 0, 0.0, {} },
	// 出現
	{ L"出現：なめらか", 1, 12.0, { original() } },
	{ L"出現：光る先端", 2, 0.0,
	  { original(), [] { Fill f = color(0xffffff, 0.4, 0.0, 100.0); f.grow = 2.0; f.blur = 4.0; f.blend = kBlendAdd; return f; }() } },
	{ L"出現：色から元へ", 2, 0.0, { original(), [] { Fill f = color(0x40c0ff, 0.6, 0.0, 100.0); f.blend = kBlendNormal; return f; }() } },
	// 波
	{ L"波：1本", 2, 0.0, { original(), color(0x40c0ff, 1.0, 0.0, 25.0) } },
	{ L"波：3本", 2, 0.0, { original(), [] { Fill f = color(0x40c0ff, 0.6, 0.0, 30.0); f.repeat = 3; return f; }() } },
	{ L"波：ぼかし", 2, 0.0,
	  { original(), [] { Fill f = color(0xffd040, 0.8, 0.0, 40.0); f.grow = 4.0; f.blur = 10.0; f.blend = kBlendScreen; return f; }() } },
	// 退場
	{ L"退場：消える", 2, 0.0, { original(), [] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.blend = kBlendSilhouette; return f; }() } },
	{ L"退場：色を通して消える", 3, 0.0,
	  { original(), color(0xff8020, 1.0, 50.0, 100.0),
		[] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.blend = kBlendSilhouette; return f; }() } },
	{ L"退場：ばらばら", 2, 0.0,
	  { original(), [] { Fill f = color(0xffffff, 1.0, 100.0, 0.0); f.displace = 12.0; f.displace_size = 20.0; f.blend = kBlendSilhouette; return f; }() } },
};

} // namespace

int count() { return static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0])); }

const Preset& get(int index) { return kPresets[std::clamp(index, 0, count() - 1)]; }

} // namespace af2::presets
