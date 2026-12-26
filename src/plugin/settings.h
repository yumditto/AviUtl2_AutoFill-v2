// 設定項目の値の写し（フィルタ処理中に値が書き換わらないよう、最初に写しておく）
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

#include "core/fill.h"
#include "core/grains.h"
#include "core/seeds.h"
#include "core/shards.h"
#include "core/speed_map.h"
#include "core/strokes.h"
#include "items.h"

namespace af2 {

struct PointSetting {
	double x = 0.0, y = 0.0, radius = 0.0, delay = 0.0;
};

struct FillSetting {
	bool on = true;
	int mode = ui::kFillOriginal;
	PIXEL_RGBA color{ 255, 255, 255, 255 };
	std::vector<GradientStop> gradient;
	int mapping = ui::kMapTrail;
	int space = ui::kSpaceRgb;	// 色空間（S17）
	int layer = 0;	// 塗り方「レイヤー」の番号（0 = なし）
	bool tile = false;
	double duration = 1.0, start = 0.0, end = 0.0;
	int repeat = 1;
	double grow = 0.0, blur = 0.0, displace = 0.0, displace_size = 50.0;
	uint32_t seed = 0;
	bool keep_shape = false;
	int order = 1, blend = ui::kBlendNormal;
	double opacity = 1.0;
};

struct Settings {
	int drive = ui::kDriveSpeed;
	double speed = 0.0;
	double progress = 0.0;
	// 進め方「時間」（S12）
	double ease_duration = 2.0, ease_power = 3.0;
	int ease_mode = ui::kEaseLinear;
	int source = ui::kSourcePoints;
	int point_count = 1;
	PointSetting points[ui::kMaxPoints];
	NoiseSeedParams noise;
	int layer = 0;	// 0 = なし
	int layer_channel = ui::kChannelAlpha;
	int edge_kind = ui::kEdgeDirection;
	double edge_angle = 0.0;
	int value_channel = ui::kChannelLuma;
	double value_duration = 2.0, value_contrast = 100.0;
	bool value_invert = false;
	bool reverse = false;
	bool trail = true;		   // 動きの跡を残す（S15）
	int loop = ui::kLoopNone;  // ループ（S10）
	double loop_period = 2.0;
	// 退場（S16）
	struct {
		int kind = ui::kExitNone;
		double length = 1.0;
		int ease_mode = ui::kEaseLinear;
		double ease_power = 3.0;
	} exit;
	// かたまりごと（S12）
	bool parts_on = false;
	int part_split = ui::kSplitApart;  // 分け方と色の差（0〜1）。S16
	double part_color = 0.15, part_min = 12.0;
	double part_delay = 0.0, part_gap = 0.0;
	int part_order = ui::kPartLeft;
	uint32_t part_seed = 0;
	// 輪郭を先に（S10）
	bool outline_first = false;
	double outline_width = 6.0, outline_inner = 1.0;
	double border = 1.0;  // 0〜1
	// 手描き（S15）
	struct {
		bool on = false, settle = true;
		StrokeParams params;
	} stroke;
	// 速度マップ
	double map_influence = 100.0;
	bool map_border = false, map_flow = true, map_turbulence = false;
	BorderSlowParams border_slow;
	FlowParams flow;
	TurbulenceParams turbulence;
	int map_layer = 0;
	int map_channel = ui::kChannelLuma;
	bool map_image = false;
	int map_image_channel = ui::kChannelLuma;
	// 境界とブリッジ
	double border_expand = 0.0;
	int wall_mode = ui::kWallNone;
	double wall_threshold = 0.5;
	bool bridge_auto = true;
	double bridge_max_distance = 0.0;  // 0 = 無制限
	bool bridge_lines = false;
	int bridge_layer = 0;
	int bridge_channel = ui::kChannelAlpha;
	double bridge_thickness = 3.0;
	int line_count = 0;
	ui::BridgeLines::Line lines[ui::BridgeLines::kMaxLines] = {};
	// 塗り1〜5（毎フレームの描画だけで使う。キャッシュのキーには入れない）
	int fill_count = 1;
	FillSetting fills[ui::kMaxFills];
	double edge_blur = 0.0;
	int composite = ui::kCompositeNone;
	bool preview_input = false;
	double char_delay = 0.0;  // オブジェクト毎の遅延（秒）
	int char_order = ui::kOrderForward;
	uint32_t char_seed = 0;
	// 先端のゆらぎ（S9）
	double wobble_amount = 0.0, wobble_size = 30.0, wobble_speed = 1.0;
	uint32_t wobble_seed = 0;
	TipStyle tip;  // 先端の網点（S10）
	// 先端の縁取り（S10）
	double line_width = 0.0, line_glow = 0.0, line_opacity = 1.0;
	PIXEL_RGBA line_color{ 255, 255, 255, 255 };
	// 先端のゆがみ・水彩・つや（S12）。amount が0なら使わない
	struct {
		double amount = 0.0, width = 120.0, size = 30.0, speed = 1.0;
		uint32_t seed = 0;
	} warp;
	struct {
		double amount = 0.0, bleed = 8.0, pool = 8.0, mottle = 0.5, size = 40.0;
		uint32_t seed = 0;
	} water;
	struct {
		double amount = 0.0, round = 13.0, angle = -127.0, shine = 0.95;
		double clear = 0.0, refract = 0.0;	// 透明度（0〜1）、屈折（px）。S13
		int back = ui::kBackScreen;
	} gloss;
	// 先端の光（S13）。amount が0なら使わない
	struct {
		double amount = 0.0, width = 3.0, tail = 40.0, spread = 40.0, spill = 1.0;
		double spark = 0.3, spark_size = 12.0, spark_speed = 1.0;
		double streak = 0.0, streak_length = 80.0, streak_angle = 0.0;
		int streak_lines = 1, front = ui::kFrontNow, tint = ui::kTintColor;
		PIXEL_RGBA core{ 255, 255, 255, 255 }, color{ 64, 160, 255, 255 };
		uint32_t seed = 0;
		double reach() const { return std::max(width * 3.0, tail); }  // 先端の後ろの、光る元がある所まで
	} light;
	int output = ui::kOutputResult;	 // 出力（S10）
	// 別のレイヤーの置き方と、絵の切りかえ（S15）
	int layer_place = ui::kPlaceCenter;
	int switch_layer = 0, switch_base = ui::kSwitchErase;
	// かけら（S15）。shard.size が0なら使わない
	ShardParams shard;
	ShardPose shard_pose;
	GrainParams grain;	// 先端の粒（S15）。amount が0なら使わない
	double exposure = 1.0;
	int view = ui::kViewResult;
	bool antialias = true;
	int resolution = ui::kResFull;
};

Settings read_settings();

} // namespace af2
