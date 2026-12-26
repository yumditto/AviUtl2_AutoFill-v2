// 1フレームの塗り（docs/01_構成案.md 2章）
//   1. 速度の積み上げ表（中間点つきの速度を台形で足す）
//   2. 入力のアルファから F を作り、T を計算する（キャッシュがあれば使う）
//   3. 今の t（速度モード：表から、進行度モード：見えている所の T の最大 × 進行度。進行度が動くときと「時間」は時間表から）
//      かたまりごとの遅延（S12）では、かたまりごとに別の t になる
//   4. GPU：T を16bit×2に分けて送り、塗る → 重ねる → 水彩・つや → 縁取り → ゆがみ → 仕上げ
#include "engine.h"

#include <algorithm>
#include <functional>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <exception>
#include <string>
#include <vector>

#include "core/arrival.h"
#include "core/char_order.h"
#include "core/color_channel.h"
#include "core/ease.h"
#include "core/fill.h"
#include "core/fill_plan.h"
#include "core/half.h"
#include "core/hash.h"
#include "core/image.h"
#include "core/loop_time.h"
#include "core/parallel.h"
#include "core/parts.h"
#include "core/pipeline.h"
#include "core/speed_table.h"
#include "effect_data.h"
#include "gpu_cache.h"
#include "items.h"
#include "log.h"
#include "readback.h"
#include "shaders/blur_ps.h"
#include "shaders/composite_ps.h"
#include "shaders/down_ps.h"
#include "shaders/final_ps.h"
#include "shaders/glow_ps.h"
#include "shaders/light_ps.h"
#include "shaders/look_ps.h"
#include "shaders/render_ps.h"
#include "shaders/slope_ps.h"
#include "shaders/streak_ps.h"
#include "shaders/warp_ps.h"

namespace af2::engine {

namespace {

constexpr LPCWSTR kSpeedItem = L"速度";	// 速度の設定名（エイリアスファイルのキーの名称と同じと見なす）
constexpr LPCWSTR kProgressItem = L"進行度";	// オブジェクト毎の遅延で、前のフレームの進行度を読む
constexpr size_t kMaxCachePerEffect = 256;	// 個別オブジェクトの文字数の上限の目安。超えたら古い物から捨てる
constexpr size_t kMaxCacheBytesPerEffect = size_t{ 1024 } << 20;  // 1つのエフェクトのキャッシュの上限（1GB）
constexpr size_t kMaxCacheBytesTotal = size_t{ 2048 } << 20;	   // 全エフェクトの合計の上限（2GB。超えたら作り直したエフェクトから古い物を捨てる）

// フィルタ処理中に値が書き換わらないよう、最初に写しておく
struct PointSetting {
	double x = 0.0, y = 0.0, radius = 0.0, delay = 0.0;
};

struct FillSetting {
	int mode = ui::kFillOriginal;
	PIXEL_RGBA color{ 255, 255, 255, 255 };
	std::vector<GradientStop> gradient;
	int mapping = ui::kMapTrail;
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
	int loop = ui::kLoopNone;  // ループ（S10）
	double loop_period = 2.0;
	// かたまりごと（S12）
	bool parts_on = false;
	double part_delay = 0.0, part_gap = 0.0;
	int part_order = ui::kPartLeft;
	uint32_t part_seed = 0;
	// 輪郭を先に（S10）
	bool outline_first = false;
	double outline_width = 6.0, outline_inner = 1.0;
	double border = 1.0;  // 0〜1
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
	double exposure = 1.0;
	int view = ui::kViewResult;
	bool antialias = true;
	int resolution = ui::kResFull;
};

Settings read_settings() {
	const auto& ui = ui::items();
	Settings s;
	s.drive = ui.drive->value;
	s.speed = ui.speed->value;
	s.progress = ui.progress->value;
	s.ease_duration = std::max(ui.ease_duration->value, 0.01);
	s.ease_mode = ui.ease_mode->value;
	s.ease_power = std::clamp(ui.ease_power->value, 1.0, 10.0);
	s.source = ui.source->value;
	s.point_count = std::clamp(ui.point_count->value, 1, ui::kMaxPoints);
	for (int k = 0; k < ui::kMaxPoints; k++) {
		const auto& p = ui.point[k];
		s.points[k] = PointSetting{ p.x->value, p.y->value, std::max(p.radius->value, 0.0), std::max(p.delay->value, 0.0) };
	}
	s.noise.duration = std::max(ui.noise_duration->value, 0.0);
	s.noise.complexity = static_cast<int>(std::lround(ui.noise_complexity->value));
	s.noise.evolution = ui.noise_evolution->value;
	s.noise.scale = ui.noise_scale->value;
	s.noise.offset_x = ui.noise_x->value;
	s.noise.offset_y = ui.noise_y->value;
	s.noise.contrast = ui.noise_contrast->value;
	s.noise.seed = static_cast<uint32_t>(std::lround(std::max(ui.noise_seed->value, 0.0)));
	s.layer = static_cast<int>(std::lround(ui.source_layer->value));
	s.layer_channel = ui.source_channel->value;
	s.edge_kind = ui.edge_kind->value;
	s.edge_angle = ui.edge_angle->value;
	s.value_channel = ui.value_channel->value;
	s.value_duration = std::max(ui.value_duration->value, 0.0);
	s.value_contrast = std::max(ui.value_contrast->value, 0.0);
	s.value_invert = ui.value_invert->value;
	s.reverse = ui.reverse->value;
	s.loop = ui.loop->value;
	s.loop_period = std::max(ui.loop_period->value, 0.01);
	s.parts_on = ui.parts_on->value;
	s.part_delay = std::max(ui.part_delay->value, 0.0);
	s.part_order = ui.part_order->value;
	s.part_seed = static_cast<uint32_t>(std::lround(std::max(ui.part_seed->value, 0.0)));
	s.part_gap = std::max(ui.part_gap->value, 0.0);
	s.outline_first = ui.outline_first->value;
	s.outline_width = std::max(ui.outline_width->value, 1.0);
	s.outline_inner = std::clamp(ui.outline_inner->value / 100.0, 0.0, 1.0);
	s.border = ui.border_strength->value / 100.0;
	s.map_influence = ui.map_influence->value;
	s.map_border = ui.map_border->value;
	s.map_flow = ui.map_flow->value;
	s.map_turbulence = ui.map_turbulence->value;
	s.border_slow = BorderSlowParams{ ui.map_border_blur->value, ui.map_border_erode->value };
	s.flow.outline = ui.flow_outline->value == ui::kOutlineEdges ? Outline::Edges : Outline::Alpha;
	s.flow.threshold = ui.flow_threshold->value / 100.0;
	s.flow.smoothness = ui.flow_smoothness->value;
	s.flow.lines = static_cast<int>(std::lround(ui.flow_lines->value));
	s.flow.line_width = ui.flow_line_width->value / 100.0;
	s.flow.inset = ui.flow_inset->value;
	s.flow.softness = ui.flow_softness->value / 100.0;
	s.flow.invert = ui.flow_invert->value;
	s.turbulence.complexity = static_cast<int>(std::lround(ui.turb_complexity->value));
	s.turbulence.evolution = ui.turb_evolution->value;
	s.turbulence.scale = ui.turb_scale->value;
	s.turbulence.brightness = ui.turb_brightness->value / 100.0;
	s.turbulence.contrast = ui.turb_contrast->value;
	s.turbulence.seed = static_cast<uint32_t>(std::lround(std::max(ui.turb_seed->value, 0.0)));
	s.map_layer = static_cast<int>(std::lround(ui.map_layer->value));
	s.map_channel = ui.map_channel->value;
	s.map_image = ui.map_image->value;
	s.map_image_channel = ui.map_image_channel->value;
	s.border_expand = ui.border_expand->value;
	s.wall_mode = ui.wall_mode->value;
	s.wall_threshold = std::clamp(ui.wall_threshold->value / 100.0, 0.0, 1.0);
	s.bridge_auto = ui.bridge_auto->value;
	s.bridge_max_distance = std::max(ui.bridge_max_distance->value, 0.0);
	s.bridge_lines = ui.bridge_lines->value;
	s.bridge_layer = static_cast<int>(std::lround(ui.bridge_layer->value));
	s.bridge_channel = ui.bridge_channel->value;
	s.bridge_thickness = std::max(ui.bridge_thickness->value, 0.0);
	// 線データ（保存された大きさが足りないときは使わない）
	const auto* data = ui.bridge_data;
	if (data && data->value && data->size >= static_cast<int>(sizeof(ui::BridgeLines))) {
		s.line_count = std::clamp(data->value->count, 0, ui::BridgeLines::kMaxLines);
		for (int i = 0; i < s.line_count; i++) s.lines[i] = data->value->lines[i];
	}
	s.exposure = ui.exposure->value;
	s.fill_count = std::clamp(ui.fill_count->value, 1, ui::kMaxFills);
	for (int k = 0; k < ui::kMaxFills; k++) {
		const auto& u = ui.fill[k];
		auto& f = s.fills[k];
		f.mode = u.mode->value;
		f.layer = static_cast<int>(std::lround(std::max(u.layer->value, 0.0)));
		f.tile = u.tile->value;
		f.color = u.color->value.get_color();
		const int num = std::clamp(u.gradient->num, 0, ui::kGradientColors);
		for (int i = 0; i < num; i++) {
			const auto& g = u.gradient->value[i];
			f.gradient.push_back(GradientStop{ g.get_position() / 100.0f, g.color.r / 255.0f, g.color.g / 255.0f, g.color.b / 255.0f, g.color.a / 255.0f });
		}
		f.mapping = u.mapping->value;
		f.duration = std::max(u.duration->value, 0.01);
		f.start = std::max(u.start->value, 0.0);
		f.end = std::max(u.end->value, 0.0);
		f.repeat = std::clamp(static_cast<int>(std::lround(u.repeat->value)), 1, kMaxBands);
		f.grow = u.grow->value;
		f.blur = std::max(u.blur->value, 0.0);
		f.displace = std::max(u.displace->value, 0.0);
		f.displace_size = std::max(u.displace_size->value, 1.0);
		f.seed = static_cast<uint32_t>(std::lround(std::max(u.seed->value, 0.0)));
		f.keep_shape = u.keep_shape->value;
		f.order = u.order->value;
		f.blend = u.blend->value;
		f.opacity = std::clamp(u.opacity->value / 100.0, 0.0, 1.0);
	}
	s.edge_blur = std::max(ui.edge_blur->value, 0.0);
	s.composite = ui.composite->value;
	s.preview_input = ui.preview_input->value;
	s.char_delay = std::max(ui.char_delay->value, 0.0);
	s.char_order = ui.char_order->value;
	s.char_seed = static_cast<uint32_t>(std::lround(std::max(ui.char_seed->value, 0.0)));
	s.wobble_amount = std::max(ui.wobble_amount->value, 0.0);
	s.wobble_size = std::max(ui.wobble_size->value, 1.0);
	s.wobble_speed = std::max(ui.wobble_speed->value, 0.0);
	s.wobble_seed = static_cast<uint32_t>(std::lround(std::max(ui.wobble_seed->value, 0.0)));
	s.tip.width = static_cast<float>(std::max(ui.tip_width->value, 0.0));
	s.tip.size = static_cast<float>(std::max(ui.tip_size->value, 1.0));
	s.tip.angle_deg = static_cast<float>(ui.tip_angle->value);
	s.tip.pattern = static_cast<TipPattern>(std::clamp(ui.tip_pattern->value, 0, 2));
	s.line_width = std::max(ui.line_width->value, 0.0);
	s.line_color = ui.line_color->value.get_color();
	s.line_glow = std::max(ui.line_glow->value, 0.0);
	s.line_opacity = std::clamp(ui.line_opacity->value / 100.0, 0.0, 1.0);
	auto seed_of = [](const FILTER_ITEM_TRACK* t) { return static_cast<uint32_t>(std::lround(std::max(t->value, 0.0))); };
	s.warp.amount = std::max(ui.warp_amount->value, 0.0);
	s.warp.width = std::max(ui.warp_width->value, 1.0);
	s.warp.size = std::max(ui.warp_size->value, 1.0);
	s.warp.speed = std::max(ui.warp_speed->value, 0.0);
	s.warp.seed = seed_of(ui.warp_seed);
	s.water.amount = std::clamp(ui.water_amount->value / 100.0, 0.0, 1.0);
	s.water.bleed = s.water.amount > 0.0 ? std::max(ui.water_bleed->value, 0.0) : 0.0;
	s.water.pool = std::max(ui.water_pool->value, 0.5);
	s.water.mottle = std::clamp(ui.water_mottle->value / 100.0, 0.0, 1.0);
	s.water.size = std::max(ui.water_size->value, 1.0);
	s.water.seed = seed_of(ui.water_seed);
	s.gloss.amount = std::clamp(ui.gloss_amount->value / 100.0, 0.0, 1.0);
	s.gloss.round = std::max(ui.gloss_round->value, 1.0);
	s.gloss.angle = ui.gloss_angle->value;
	s.gloss.shine = std::max(ui.gloss_shine->value / 100.0, 0.0);
	s.gloss.clear = std::clamp(ui.gloss_clear->value / 100.0, 0.0, 1.0);
	s.gloss.refract = ui.gloss_refract->value;
	s.gloss.back = ui.gloss_back->value;
	s.light.amount = std::max(ui.light_amount->value / 100.0, 0.0);
	s.light.front = ui.light_front->value;
	s.light.core = ui.light_core->value.get_color();
	s.light.tint = ui.light_tint->value;
	s.light.color = ui.light_color->value.get_color();
	s.light.width = std::max(ui.light_width->value, 0.5);
	s.light.tail = std::max(ui.light_tail->value, 1.0);
	s.light.spread = std::max(ui.light_spread->value, 2.0);
	s.light.spill = std::clamp(ui.light_spill->value / 100.0, 0.0, 1.0);
	s.light.spark = std::clamp(ui.light_spark->value / 100.0, 0.0, 1.0);
	s.light.spark_size = std::max(ui.light_spark_size->value, 2.0);
	s.light.spark_speed = std::max(ui.light_spark_speed->value, 0.0);
	s.light.streak = std::max(ui.light_streak->value / 100.0, 0.0);
	s.light.streak_length = std::max(ui.light_streak_length->value, 4.0);
	s.light.streak_angle = ui.light_streak_angle->value;
	s.light.streak_lines = std::clamp(ui.light_streak_lines->value, 1, 3);
	s.light.seed = seed_of(ui.light_seed);
	s.output = ui.output->value;
	s.view = ui.view->value;
	s.antialias = ui.antialias->value;
	s.resolution = ui.resolution->value;
	return s;
}

double fps_of(const FILTER_PROC_VIDEO* v) {
	const auto* sc = v->scene;
	if (sc && sc->rate > 0 && sc->scale > 0) return static_cast<double>(sc->rate) / sc->scale;
	return 30.0;
}

bool same_value(double a, double b) { return std::fabs(a - b) <= 1e-6 * std::max(1.0, std::fabs(b)); }

// 速度を読むフレーム番号の基準を決める（未確認事項9）。
// 今のフレームで、オブジェクト基準とシーン基準の両方を読み、今の設定値と一致する方を使う
int detect_frame_base(FILTER_PROC_VIDEO* v, EffectData* d, LPCWSTR item, double value_now) {
	EDIT_SECTION* e = v->edit;
	const auto* o = v->object;
	if (!e || !e->get_effect_track_value || !o->effect_handle) return d->frame_base;
	double v0 = 0.0, v1 = 0.0;
	const bool ok0 = e->get_effect_track_value(o->effect_handle, item, o->frame, &v0);
	const bool ok1 = e->get_effect_track_value(o->effect_handle, item, o->frame_s + o->frame, &v1);
	const bool m0 = ok0 && same_value(v0, value_now);
	const bool m1 = ok1 && same_value(v1, value_now);
	int base = d->frame_base;
	// 今の基準で合っているなら変えない（個別オブジェクトで時間がずれたパーツが、たまたま逆の基準で合っても切り替えない）
	const bool current_ok = (base == 0 && m0) || (base == 1 && m1);
	if (!current_ok) {
		if (m0 && !m1) base = 0;
		if (m1 && !m0) base = 1;
	}
	if (base != d->frame_base) {
		d->frame_base = base;
		log::verbose(L"%lsを読むフレーム番号：%ls（今のフレーム=%d、開始フレーム=%d、オブジェクト基準で%.3f、シーン基準で%.3f、今の値%.3f）",
				  item, base == 0 ? L"オブジェクト基準" : L"シーン基準", o->frame, o->frame_s, v0, v1, value_now);
	}
	if (!m0 && !m1) return -2;	// どちらも合わない（読めない）
	return base;
}

// トラックの値を、オブジェクトの先頭からのフレーム（小数可）で読む。前後のフレームを直線でつなぐ。
// 0より前は0フレーム目の値。読めなければ false
bool track_at(FILTER_PROC_VIDEO* v, EffectData* d, LPCWSTR item, double value_now, double frame, double& out) {
	EDIT_SECTION* e = v->edit;
	const auto* o = v->object;
	if (!e || !e->get_effect_track_value || !o->effect_handle) return false;
	int base = detect_frame_base(v, d, item, value_now);
	if (base == -2) return false;
	if (base < 0) base = 0;	 // どちらの基準でも今の値と合う（先頭が0フレーム目など）
	const int offset = base == 1 ? o->frame_s : 0;
	frame = std::max(frame, 0.0);
	const int f0 = static_cast<int>(std::floor(frame));
	const double w = frame - f0;
	double v0 = 0.0, v1 = 0.0;
	if (!e->get_effect_track_value(o->effect_handle, item, offset + f0, &v0)) return false;
	if (w > 1e-9) {
		if (!e->get_effect_track_value(o->effect_handle, item, offset + f0 + 1, &v1)) return false;
		v0 += (v1 - v0) * w;
	}
	out = v0;
	return true;
}

// 速度の積み上げ表。速度の設定文字列・区間・fps・長さ・露出が同じなら作り直さない
const SpeedTable& speed_table(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s) {
	const auto* o = v->object;
	const double fps = fps_of(v);
	const int frames = std::max(o->frame_total, 1);
	EDIT_SECTION* e = v->edit;
	const int base = detect_frame_base(v, d, kSpeedItem, s.speed);

	std::string key;
	if (e && e->get_effect_item_value && o->effect_handle) {
		LPCSTR str = e->get_effect_item_value(o->effect_handle, kSpeedItem);
		if (str) key = str;
	}
	if (e && e->get_object_section_num && o->handle) {
		const int n = e->get_object_section_num(o->handle);
		key += "|sections=" + std::to_string(n);
		for (int i = 0; i < n && e->get_object_section_frame; i++) key += "," + std::to_string(e->get_object_section_frame(o->handle, i));
	}
	key += "|fps=" + std::to_string(fps) + "|frames=" + std::to_string(frames) + "|exp=" + std::to_string(s.exposure) +
		   "|base=" + std::to_string(base) + "|start=" + std::to_string(o->frame_s);
	if (base == -2) key += "|const=" + std::to_string(s.speed);  // 読めないときは今の速度で一定
	if (key == d->speed.key && !d->speed.table.empty()) return d->speed.table;

	d->speed.key = key;
	std::vector<double> speeds;
	if (base >= -1 && e && e->get_effect_track_value) {
		const int offset = base == 1 ? o->frame_s : 0;
		speeds.reserve(static_cast<size_t>(frames) + 1);
		for (int f = 0; f <= frames; f++) {
			double val = 0.0;
			if (!e->get_effect_track_value(o->effect_handle, kSpeedItem, offset + f, &val)) break;
			speeds.push_back(val);
		}
	}
	if (speeds.size() >= 2) {
		d->speed.table.build(speeds, fps, s.exposure);
		d->speed.from_track = true;
		log::verbose(L"速度の表を作った：%d フレーム、最後の t=%.1f", static_cast<int>(speeds.size()),
				  d->speed.table.values().back());
	} else {
		d->speed.table.build_constant(s.speed, fps, s.exposure, frames + 1);
		d->speed.from_track = false;
		log::warn(L"速度をフレームごとに読めないので、今の値 %.1f で一定として表を作った", s.speed);
	}
	return d->speed.table;
}

// 進行度の時間表（進行度モード）。進行度をオブジェクトの各フレームで読んで持つ。
// 設定文字列・区間・fps・長さ・基準が同じで、今のフレームの値も合っていれば作り直さない。
// 読めないとき、または進行度が動かないとき（キーフレームなし）は nullptr（前の動き：t を「速度」で秒に直す）
const ProgressTimeline* progress_timeline(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s) {
	const auto* o = v->object;
	EDIT_SECTION* e = v->edit;
	if (!e || !e->get_effect_track_value || !o->effect_handle) return nullptr;
	const double fps = fps_of(v);
	const int frames = std::max(o->frame_total, 1);
	int base = detect_frame_base(v, d, kProgressItem, s.progress);
	// 今の値とどちらの基準でも合わないとき（個別オブジェクトのパーツの時間がずれている等）は、前に決まった基準を使う
	if (base == -2) base = d->frame_base;
	if (base < 0) base = 0;
	const int offset = base == 1 ? o->frame_s : 0;

	std::string key;
	if (e->get_effect_item_value) {
		LPCSTR str = e->get_effect_item_value(o->effect_handle, kProgressItem);
		if (str) key = str;
	}
	if (e->get_object_section_num && o->handle) {
		const int n = e->get_object_section_num(o->handle);
		key += "|sections=" + std::to_string(n);
		for (int i = 0; i < n && e->get_object_section_frame; i++) key += "," + std::to_string(e->get_object_section_frame(o->handle, i));
	}
	key += "|fps=" + std::to_string(fps) + "|frames=" + std::to_string(frames) + "|base=" + std::to_string(base) +
		   "|start=" + std::to_string(o->frame_s);
	auto& pc = d->progress;
	// 設定の文字列が同じでも、トラックをこのフレームで読んだ値が表と違えば作り直す（スクリプトのイージングの用心）。
	// 比べるのはトラックそのものの値（パーツごとの時間のずれが入った「今の値」とは比べない）
	bool stale = key != pc.key || pc.timeline.empty();
	if (!stale && o->frame >= 0 && o->frame < static_cast<int>(pc.timeline.values().size())) {
		double now = 0.0;
		if (e->get_effect_track_value(o->effect_handle, kProgressItem, offset + o->frame, &now))
			stale = !same_value(pc.timeline.values()[static_cast<size_t>(o->frame)], now);
	}
	if (stale) {
		pc.key = key;
		std::vector<double> values;
		values.reserve(static_cast<size_t>(frames) + 1);
		for (int f = 0; f <= frames; f++) {
			double val = 0.0;
			if (!e->get_effect_track_value(o->effect_handle, kProgressItem, offset + f, &val)) break;
			values.push_back(val);
		}
		pc.from_track = values.size() >= 2;
		pc.timeline.build(std::move(values), fps);
		if (pc.from_track)
			log::verbose(L"進行度の表を作った：%d フレーム（%ls）", static_cast<int>(pc.timeline.values().size()),
					  pc.timeline.animated() ? L"動きあり" : L"動きなし");
		else
			log::warn(L"進行度をフレームごとに読めないので、塗り2〜5の開始などは前の動きで計算する");
	}
	if (!pc.from_track || !pc.timeline.animated()) return nullptr;
	return &pc.timeline;
}

ArrivalCache& cache_slot(EffectData* d, CacheId id) {
	auto& c = d->arrival[id];
	c.last_used = ++d->use_counter;
	return c;
}

// 作り直したキャッシュの大きさを数え、上限を超えたら古い物から捨てる（今の物は残す）。戻り値は全エフェクトの合計バイト数
size_t settle_cache(EffectData* d, ArrivalCache& current) {
	const size_t bytes = (current.packed.data.size() + current.geom_half.size()) * sizeof(uint16_t) + field_bytes(current.field) +
						 current.parts.size() * (sizeof(Part) + sizeof(VisibleRange));
	d->set_bytes(current, bytes);
	while (d->arrival.size() > 1 &&
		   (d->arrival.size() > kMaxCachePerEffect || d->cache_bytes > kMaxCacheBytesPerEffect || cache_total_bytes() > kMaxCacheBytesTotal)) {
		auto oldest = d->arrival.end();
		for (auto it = d->arrival.begin(); it != d->arrival.end(); ++it) {
			if (&it->second == &current) continue;
			if (oldest == d->arrival.end() || it->second.last_used < oldest->second.last_used) oldest = it;
		}
		if (oldest == d->arrival.end()) break;
		d->set_bytes(oldest->second, 0);
		d->arrival.erase(oldest);
	}
	return cache_total_bytes();
}

// ログ用：UTF-8 → ワイド文字（日本語の段階名）
std::wstring to_wide(const std::string& s) {
	std::wstring out;
	for (size_t i = 0; i < s.size();) {
		const unsigned char c = static_cast<unsigned char>(s[i]);
		uint32_t cp = c;
		int len = 1;
		if (c >= 0xf0) { cp = c & 0x07; len = 4; }
		else if (c >= 0xe0) { cp = c & 0x0f; len = 3; }
		else if (c >= 0xc0) { cp = c & 0x1f; len = 2; }
		for (int k = 1; k < len && i + k < s.size(); k++) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3f);
		i += static_cast<size_t>(len);
		if (cp >= 0x10000) {
			cp -= 0x10000;
			out += static_cast<wchar_t>(0xd800 + (cp >> 10));
			out += static_cast<wchar_t>(0xdc00 + (cp & 0x3ff));
		} else {
			out += static_cast<wchar_t>(cp);
		}
	}
	return out;
}


// 別レイヤーの画像を読む。値はアルファ、または輝度×アルファ（0〜1）
// layer は画面に出ているレイヤー番号（1始まり）。"layer:N" の N は0始まりなので1を引く（docs/05 #12）
// purpose：0 = 始点、1 = 速度マップ、2 = ブリッジ（ログとリソース名を分ける）
enum LayerPurpose { kLayerSource = 0, kLayerSpeedMap = 1, kLayerBridge = 2 };

bool read_layer(FILTER_PROC_VIDEO* v, EffectData* d, int purpose, int layer, int channel, ImageF& value, uint64_t& hash) {
	static const wchar_t* const kLabels[3] = { L"レイヤー始点", L"速度マップのレイヤー", L"ブリッジのレイヤー" };
	static const LPCWSTR kResources[3] = { L"resource:af2_layer_src", L"resource:af2_layer_map", L"resource:af2_layer_bridge" };
	const wchar_t* label = kLabels[purpose];
	wchar_t name[32];
	std::swprintf(name, 32, L"layer:%d", layer - 1);
	const LPCWSTR kRes = kResources[purpose];
	int lw = 0, lh = 0;
	bool ok = v->copy_image_resource(kRes, name) && v->get_image_resource_size(kRes, &lw, &lh) && lw > 0 && lh > 0;
	std::vector<PIXEL_RGBA> px;
	if (ok) {
		px.resize(static_cast<size_t>(lw) * static_cast<size_t>(lh));
		ok = v->get_image_resource_data(kRes, px.data(), lw, lh, lw * 4, OUTPUT_PIXEL_FORMAT::RGBA);
	}
	v->release_image_resource(kRes);
	// レイヤー番号の基準は未確認（docs/05 #12）。読めたかどうかと大きさを、変わったときだけログに出す
	const int state = ok ? lw * 100000 + lh : -1;
	if (d->last_layer[purpose] != layer || d->last_layer_state[purpose] != state) {
		d->last_layer[purpose] = layer;
		d->last_layer_state[purpose] = state;
		if (ok) log::info(L"%ls：レイヤー%d（\"%ls\"）を読んだ（%dx%d）", label, layer, name, lw, lh);
		else log::warn(L"%ls：レイヤー%d（\"%ls\"）を読めない", label, layer, name);
	}
	if (!ok) return false;
	value = ImageF(lw, lh);
	for (size_t i = 0; i < px.size(); i++) {
		const auto& p = px[i];
		value.pixels[i] = channel_value(p.r, p.g, p.b, p.a, static_cast<ColorChannel>(channel), true);
	}
	hash = hash_bytes(px.data(), px.size() * sizeof(PIXEL_RGBA), static_cast<uint64_t>(channel));
	return true;
}

// 進め方「時間」の表（S12）。かかる時間とイージングが同じなら作り直さない
const ProgressTimeline& ease_timeline(EffectData* d, const Settings& s) {
	auto& c = d->ease;
	if (c.mode != s.ease_mode || c.power != s.ease_power || c.duration != s.ease_duration) {
		c.mode = s.ease_mode;
		c.power = s.ease_power;
		c.duration = s.ease_duration;
		c.timeline.build(ease_progress(static_cast<Ease>(s.ease_mode), s.ease_power), kEaseSamples / s.ease_duration);
	}
	return c.timeline;
}

// 描画1回の時間の内訳（遅い所を実機のログで見つけるため）。同じ物が続くとうるさいので、間をあけて平均を出す
enum FrameStage { kStageRead = 0, kStageCheck, kStageCalc, kStagePlan, kStageSend, kStageDraw, kStageCount };
struct FrameRecord {
	double ms[kStageCount] = {};
	int drawn = 0, fills = 0;  // 描いた塗り／塗りの数
	bool calculated = false;   // 到達時間を計算し直した
	bool waiting = false;	   // まだ始まっていない（読み戻しも計算もしない）
	bool as_is = false;		   // 塗り終わっていて、元画像のまま
	double t = 0.0, t_full = 0.0;  // 今の先端と、全部塗り終わる先端（px。等速のとき、始点からの道のり）
	bool all_reached = true;	   // どこからも届かない所が無い
};
class FrameStats {
public:
	void add(const FrameRecord& r) {
		using Clock = std::chrono::steady_clock;
		std::lock_guard<std::mutex> lock(mutex_);
		const auto now = Clock::now();
		if (count_ == 0 && lines_ == 0) next_ = now + std::chrono::seconds(5);
		for (int i = 0; i < kStageCount; i++) sum_[i] += r.ms[i];
		drawn_ += r.drawn;
		fills_ += r.fills;
		calculated_ += r.calculated;
		waiting_ += r.waiting;
		as_is_ += r.as_is;
		// 塗り終わらない理由を見るため、いちばん進んだフレームを残す
		if (r.t_full > 0.0 && r.t / r.t_full >= t_ / t_full_) {
			t_ = r.t;
			t_full_ = r.t_full;
		}
		all_reached_ = all_reached_ && r.all_reached;
		count_++;
		if (now < next_) return;
		// 計算し直した時間は平均に混ぜない（点を動かしたときなどの重い分と、毎フレームかかる分を分けて見るため）
		const double k = 1.0 / count_;
		double total = 0.0;
		for (int i = 0; i < kStageCount; i++)
			if (i != kStageCalc) total += sum_[i] * k;
		log::verbose(L"描画の平均（%d 回）：%.2f ms（読み戻し=%.2f 確認=%.2f 準備=%.2f 送る=%.2f 描く=%.2f）、ほかに到達時間の計算 %d 回（1回 %.1f ms）、"
				  L"始まる前 %d 回、塗り終わり %d 回、描いた塗り %d / %d、いちばん進んだ先端 %.0f / %.0f、届かない所 %ls",
				  count_, total, sum_[kStageRead] * k, sum_[kStageCheck] * k, sum_[kStagePlan] * k, sum_[kStageSend] * k, sum_[kStageDraw] * k,
				  calculated_, calculated_ > 0 ? sum_[kStageCalc] / calculated_ : 0.0, waiting_, as_is_, drawn_, fills_,
				  t_, t_full_, all_reached_ ? L"なし" : L"あり");
		for (double& s : sum_) s = 0.0;
		count_ = drawn_ = fills_ = calculated_ = waiting_ = as_is_ = 0;
		t_ = 0.0;
		t_full_ = 1.0;
		all_reached_ = true;
		next_ = now + (++lines_ < 3 ? std::chrono::seconds(10) : std::chrono::seconds(60));
	}

private:
	std::mutex mutex_;
	double sum_[kStageCount] = {};
	int count_ = 0, drawn_ = 0, fills_ = 0, calculated_ = 0, waiting_ = 0, as_is_ = 0, lines_ = 0;
	double t_ = 0.0, t_full_ = 1.0;
	bool all_reached_ = true;
	std::chrono::steady_clock::time_point next_;
};
FrameStats g_frame_stats;

// 段階ごとの時間を測る
class StageTimer {
public:
	explicit StageTimer(FrameRecord& r) : record_(r), start_(std::chrono::steady_clock::now()) {}
	void end(FrameStage stage) {
		const auto now = std::chrono::steady_clock::now();
		record_.ms[stage] += std::chrono::duration<double, std::milli>(now - start_).count();
		start_ = now;
	}

private:
	FrameRecord& record_;
	std::chrono::steady_clock::time_point start_;
};

// 今の時刻の求め方（速度・進行度・時間）。秒はオブジェクトの先頭からの秒、full は進行度100%の t
struct Now {
	double t = 0.0, sec = 0.0;
};
struct FrameClock {
	std::function<Now(double delay, double full)> now;			  // delay 秒だけ遅れて始まる物の、今
	std::function<double(double sec, double full)> t_at;		  // その秒の t（今より前）
	std::function<double(double t, double full)> sec_at;		  // t に届いた秒
	bool per_full = false;	// t と秒の対応が full で変わる（進行度の表・時間）
};

FrameClock make_clock(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s, const SpeedTable& table) {
	FrameClock c;
	const auto* obj = v->object;
	// 逆再生（S9）：オブジェクトの最後から読む（最後のフレームの絵が最初に出て、塗られた逆の順に消える）
	const double frame = s.reverse ? std::max(obj->frame_total - 1, 0) - obj->frame : obj->frame;
	// ループ（S10）：遅延を引いたあとの秒を、周期で繰り返す（往復は行って戻る）。始まる前（負）はそのまま
	auto looped = [&s](double sec) { return loop_time(sec, s.loop, s.loop_period); };
	const bool remapped = s.reverse || s.loop != ui::kLoopNone;	 // オブジェクトのフレームと読む時刻が違う
	if (s.drive == ui::kDriveSpeed) {
		const double fps = std::max(table.fps(), 1e-6);
		c.now = [=, &table](double delay, double) {
			Now n;
			n.sec = looped(frame / fps - delay);
			n.t = table.t_at_frame(n.sec * fps);
			return n;
		};
		c.t_at = [&table](double sec, double) { return table.t_at_sec(sec); };
		c.sec_at = [&table](double t, double) { return table.sec_at_t(t); };
		return c;
	}
	const ProgressTimeline* tl = s.drive == ui::kDriveTime ? &ease_timeline(d, s) : progress_timeline(v, d, s);
	if (tl) {
		// 進行度が動くときと「時間」：秒はオブジェクトの先頭からの秒。今の t も、塗りの開始・終了・繰り返しの帯も、
		// 「その秒の進行度」から作る（イージングが、塗り2〜5やオブジェクト毎の遅延にもそのまま遅れて付く）
		// 今の時刻：個別オブジェクトのパーツなどで時間がずれていると、オブジェクトのフレームの値と「今の進行度」が合わない。
		// そのときは表の中で今の進行度と同じ値になる、いちばん近い時刻を今とする（パーツごとに毎フレーム同じ答えになる）
		double base = frame / fps_of(v), matched = 0.0;
		const bool own = s.drive == ui::kDriveProgress && !remapped;
		if (own && tl->sec_matching(s.progress, base, matched)) base = matched;
		const double progress = s.progress;
		c.now = [=](double delay, double full) {
			Now n;
			n.sec = looped(base - delay);
			// 遅延がなければ、今の t は「今の進行度」そのもの（表の誤差を入れない）
			if (own && delay <= 0.0) n.t = progress >= 100.0 ? ProgressTimeline::kFull : std::clamp(progress, 0.0, 100.0) / 100.0 * full;
			else n.t = tl->t_at(n.sec, full);
			return n;
		};
		c.t_at = [tl](double sec, double full) { return tl->t_at(sec, full); };
		c.sec_at = [tl](double t, double full) { return tl->sec_reaching(t, full); };
		c.per_full = true;
		return c;
	}
	// 進行度が動かないとき（キーフレームなし）や読めないとき：t を「速度」欄の値で秒に直す（前からの決定事項）
	// 遅延：遅延の分だけ前のフレームで進行度を読む。読めなければ今の t から遅延の分を引く
	const double rate = s.speed > 1e-6 ? s.speed : 1.0;
	const double fps = fps_of(v);
	c.now = [=, &s](double delay, double full) {
		double progress = s.progress, shift = 0.0;
		if (delay > 0.0 || remapped) {
			double p = 0.0;
			const double at = looped(frame / fps - delay) * fps;
			if (track_at(v, d, kProgressItem, s.progress, at, p)) progress = at < 0.0 ? 0.0 : p;
			else shift = delay * rate;
		}
		Now n;
		n.t = std::clamp(progress, 0.0, 100.0) / 100.0 * full - shift;
		n.sec = n.t / rate;
		if (progress >= 100.0 && shift == 0.0) n.t = ProgressTimeline::kFull;  // 100%では届く所を全部埋める（先端のぼかしも残さない）
		return n;
	};
	c.t_at = [rate](double sec, double) { return sec * rate; };
	c.sec_at = [rate](double t, double) { return t / rate; };
	return c;
}

// 形の外の T を延ばす距離（px）。拡大する塗りと、先端のゆがみで使う。
// 段階にする（拡大を動かしても、毎フレーム作り直さないように）：16, 32, 64, … px
double extend_distance(const Settings& s) {
	double need = s.warp.amount;
	for (int k = 0; k < s.fill_count; k++)
		if (!s.fills[k].keep_shape) need = std::max(need, s.fills[k].grow);
	if (need <= 0.0) return 0.0;
	double px = 16.0;
	while (px < need + 2.0) px *= 2.0;
	return px;
}

// 入力の画像と設定から T を用意する（同じ物があれば使い回す）。計算できないときは nullptr
ArrivalCache* update_arrival(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s, const std::function<double(double)>& sec_to_t, int w, int h,
							 FrameRecord& record, StageTimer& timer) {
	// 読み戻し用のメモリは使い回す（毎フレーム作ると、0で埋める時間がかかる）
	static thread_local std::vector<PIXEL_RGBA> t_pixels;
	static thread_local std::vector<uint8_t> t_alpha;
	std::vector<PIXEL_RGBA>& pixels = t_pixels;	 // thread_local を毎回引かないように、参照で持つ
	std::vector<uint8_t>& alpha8 = t_alpha;
	const bool need_color = s.source == ui::kSourceBrightness || s.map_flow || s.map_image || s.wall_mode != ui::kWallNone;
	const size_t n_px = static_cast<size_t>(w) * static_cast<size_t>(h);
	timer.end(kStagePlan);
	readback::read_input(v, w, h, need_color, pixels, alpha8);
	timer.end(kStageRead);
	Hasher hf(3);	// 始点に関係しない所（形・境界・橋・速度マップ）
	Hasher hs(2);	// 始点
	hf.add(w);
	hf.add(h);
	hf.add_bytes(alpha8.data(), n_px);
	hf.add(s.border);
	hs.add(s.source);
	ImageF layer_value;
	if (s.source == ui::kSourcePoints) {
		hs.add(s.point_count);
		for (int k = 0; k < s.point_count; k++) {
			const auto& p = s.points[k];
			hs.add(p.x);
			hs.add(p.y);
			hs.add(p.radius);
			hs.add(sec_to_t(p.delay));
		}
	} else if (s.source == ui::kSourceNoise) {
		const auto& n = s.noise;  // 構造体の隙間を混ぜないよう、1つずつ足す
		hs.add(n.duration);
		hs.add(n.complexity);
		hs.add(n.evolution);
		hs.add(n.scale);
		hs.add(n.offset_x);
		hs.add(n.offset_y);
		hs.add(n.contrast);
		hs.add(n.seed);
		hs.add(s.drive);
		hs.add(s.speed);
		if (s.drive == ui::kDriveSpeed) hs.add_bytes(d->speed.key.data(), d->speed.key.size());	 // 秒 → t の表
	} else if (s.source == ui::kSourceEdge) {
		hs.add(s.edge_kind);
		if (s.edge_kind == ui::kEdgeDirection) hs.add(s.edge_angle);
	} else if (s.source == ui::kSourceBrightness) {
		hs.add(s.value_channel);
		hs.add(s.value_duration);
		hs.add(s.value_contrast);
		hs.add(s.value_invert);
		hs.add(s.drive);
		hs.add(s.speed);
		if (s.drive == ui::kDriveSpeed) hs.add_bytes(d->speed.key.data(), d->speed.key.size());
		hs.add_bytes(pixels.data(), pixels.size() * sizeof(PIXEL_RGBA));  // 色を使う
	} else {
		hs.add(s.layer);
		hs.add(s.layer_channel);
		uint64_t layer_hash = 0;
		const bool ok = s.layer > 0 && read_layer(v, d, kLayerSource, s.layer, s.layer_channel, layer_value, layer_hash);
		hs.add(ok);
		hs.add(layer_hash);
	}
	// 速度マップ
	hf.add(s.map_influence);
	hf.add(s.map_border);
	hf.add(s.map_flow);
	hf.add(s.map_turbulence);
	if (s.map_border) {
		hf.add(s.border_slow.blur);
		hf.add(s.border_slow.erode);
	}
	if (s.map_flow) {
		const auto& f = s.flow;
		hf.add(f.outline);
		hf.add(f.threshold);
		hf.add(f.smoothness);
		hf.add(f.lines);
		hf.add(f.line_width);
		hf.add(f.inset);
		hf.add(f.softness);
		hf.add(f.invert);
		if (f.outline == Outline::Edges) hf.add_bytes(pixels.data(), pixels.size() * sizeof(PIXEL_RGBA));	// 輝度も使う
	}
	if (s.map_turbulence) {
		const auto& t = s.turbulence;
		hf.add(t.complexity);
		hf.add(t.evolution);
		hf.add(t.scale);
		hf.add(t.brightness);
		hf.add(t.contrast);
		hf.add(t.seed);
	}
	// 元画像の明るさ・色を速度マップに（S9）と、線画の線（S9）。どちらも色を使う
	hf.add(s.map_image);
	if (s.map_image) hf.add(s.map_image_channel);
	hf.add(s.wall_mode);
	if (s.wall_mode != ui::kWallNone) hf.add(s.wall_threshold);
	if (s.map_image || s.wall_mode != ui::kWallNone) hf.add_bytes(pixels.data(), pixels.size() * sizeof(PIXEL_RGBA));
	// 輪郭を先に（S10）：帯は形の結果、中の開始は始点から先の結果
	hf.add(s.outline_first);
	if (s.outline_first) {
		hf.add(s.outline_width);
		hs.add(s.outline_inner);
	}
	// 形の外の T を延ばす距離
	const double extend_px = extend_distance(s);
	hf.add(extend_px);
	// 形の距離は、拡大縮小を使う塗り・ゆがみ・水彩・つやがあるときだけ作って送る
	bool need_geom = extend_px > 0.0 || s.water.amount > 0.0 || s.gloss.amount > 0.0;
	for (int k = 0; k < s.fill_count; k++)
		if (s.fills[k].grow < 0.0) need_geom = true;
	hf.add(need_geom);
	const bool need_soft_edge = s.water.amount > 0.0 || s.gloss.amount > 0.0;
	hf.add(need_soft_edge);
	// 確認表示用の画像は、表示するときだけ作る
	const bool need_view = s.view == ui::kViewSpeedMap || s.view == ui::kViewBorders || s.composite == ui::kCompositeSpeedMap;
	hf.add(need_view);
	// 計算解像度（1/2・等倍・2倍）。T は出力の px に直すので、速度の意味は変わらない
	const double calc_scale = s.resolution == ui::kResHalf ? 0.5 : s.resolution == ui::kResDouble ? 2.0 : 1.0;
	hf.add(calc_scale);
	// 境界とブリッジ
	hf.add(s.border_expand);
	// かたまりごと（S12）：自動ブリッジの代わりに、まとめる距離までをつなぐ
	hf.add(s.parts_on);
	if (s.parts_on) {
		hf.add(s.part_gap);
	} else {
		hf.add(s.bridge_auto);
		if (s.bridge_auto) hf.add(s.bridge_max_distance);
	}
	hf.add(s.bridge_thickness);
	hf.add(s.bridge_lines);
	if (s.bridge_lines) {
		hf.add(s.line_count);
		for (int i = 0; i < s.line_count; i++) {
			hf.add(s.lines[i].x0);
			hf.add(s.lines[i].y0);
			hf.add(s.lines[i].x1);
			hf.add(s.lines[i].y1);
		}
	}
	ImageF bridge_layer_value;
	hf.add(s.bridge_layer);
	if (s.bridge_layer > 0) {
		uint64_t h2 = 0;
		const bool ok = read_layer(v, d, kLayerBridge, s.bridge_layer, s.bridge_channel, bridge_layer_value, h2);
		hf.add(ok);
		hf.add(h2);
		hf.add(s.bridge_channel);
	}
	ImageF map_layer_value;
	hf.add(s.map_layer);
	if (s.map_layer > 0) {
		uint64_t h2 = 0;
		const bool ok = read_layer(v, d, kLayerSpeedMap, s.map_layer, s.map_channel, map_layer_value, h2);
		hf.add(ok);
		hf.add(h2);
		hf.add(s.map_channel);
	}
	// A に入れる物：かたまりごとのときは番号、始点の表示だけは始点の強さ
	const bool pack_parts = s.parts_on && s.view != ui::kViewSeeds;
	hs.add(pack_parts);
	const uint64_t field_key = hf.value();
	hs.add(field_key);
	const uint64_t key = hs.value();

	ArrivalCache& c = cache_slot(d, CacheId{ v->object->id, v->object->index });
	timer.end(kStageCheck);
	if (c.valid && c.key == key && c.width == w && c.height == h) return &c;

	// 始点だけ変わった（点を動かした等）なら、途中の結果を使い回して FMM から先だけ計算する
	const bool reuse_field = c.field_valid && c.field_key == field_key && c.field.width == w && c.field.height == h;
	const auto start = std::chrono::steady_clock::now();
	ArrivalInput in;
	in.alpha = ImageF(w, h);
	for (size_t i = 0; i < alpha8.size(); i++) in.alpha.pixels[i] = alpha8[i] / 255.0f;
	if (s.map_flow && !reuse_field) {
		in.luma = ImageF(w, h);
		for (size_t i = 0; i < pixels.size(); i++) {
			const auto& p = pixels[i];
			in.luma.pixels[i] = (0.299f * p.r + 0.587f * p.g + 0.114f * p.b) / 255.0f * (p.a / 255.0f);
		}
	}
	in.border = s.border;
	in.border_expand = s.border_expand;
	in.bridge_auto = s.bridge_auto;
	in.bridge_max_distance = s.bridge_max_distance;
	in.bridge_thickness = s.bridge_thickness;
	if (s.bridge_lines) {
		for (int i = 0; i < s.line_count; i++) {
			const auto& l = s.lines[i];
			in.bridge_lines.push_back(Segment{ l.x0 + w * 0.5, l.y0 + h * 0.5, l.x1 + w * 0.5, l.y1 + h * 0.5 });
		}
	}
	in.bridge_layer = std::move(bridge_layer_value);
	in.map_border = s.map_border;
	in.map_flow = s.map_flow;
	in.map_turbulence = s.map_turbulence;
	in.border_slow = s.border_slow;
	in.flow = s.flow;
	in.turbulence = s.turbulence;
	in.map_layer = std::move(map_layer_value);
	in.map_influence = s.map_influence;
	in.source = s.source == ui::kSourcePoints		? SourceKind::Points
				: s.source == ui::kSourceNoise		? SourceKind::Noise
				: s.source == ui::kSourceEdge		? SourceKind::Edge
				: s.source == ui::kSourceBrightness ? SourceKind::Brightness
													: SourceKind::Layer;
	// 元画像の色の値（アルファで割っていない色。透明な所は使わない）
	auto own_channel = [&](int channel) {
		ImageF img(w, h);
		for (size_t i = 0; i < pixels.size(); i++) {
			const auto& p = pixels[i];
			img.pixels[i] = channel_value(p.r, p.g, p.b, p.a, static_cast<ColorChannel>(channel), false);
		}
		return img;
	};
	if (s.source == ui::kSourceBrightness) {
		in.source_value = own_channel(s.value_channel);
		in.value_duration = s.value_duration;
		in.value_contrast = s.value_contrast;
		in.value_invert = s.value_invert;
	}
	in.outline_first = s.outline_first;
	in.outline_width = s.outline_width;
	in.outline_inner = s.outline_inner;
	in.edge_mode = s.edge_kind == ui::kEdgeOutline ? EdgeMode::Outline : EdgeMode::Direction;
	in.edge_angle = s.edge_angle;
	// 形だけで決まる入力（色の速度マップ・線画の線）は、形を使い回すときは作らない（線は field に残してある）
	if (s.map_image && !reuse_field) in.map_image = own_channel(s.map_image_channel);
	if (s.wall_mode != ui::kWallNone && !reuse_field)
		in.wall = line_walls(in.alpha, own_channel(ui::kChannelLuma), s.wall_mode == ui::kWallDark, s.wall_threshold);
	in.split_parts = s.parts_on;
	in.part_gap = s.part_gap;
	in.pack_parts = pack_parts;
	for (int k = 0; k < s.point_count; k++) {
		const auto& p = s.points[k];
		// かたまりごとのときは、かたまりの中心からの位置
		in.points.push_back(Source{ p.x + (s.parts_on ? 0.0 : w * 0.5), p.y + (s.parts_on ? 0.0 : h * 0.5), p.radius, sec_to_t(p.delay) });
	}
	in.noise = s.noise;
	in.sec_to_t = sec_to_t;
	in.layer_value = std::move(layer_value);
	in.extend_px = extend_px;
	in.need_geom = need_geom;
	in.need_soft_edge = need_soft_edge;
	in.need_view = need_view;
	in.scale = calc_scale;

	ArrivalOutput out;
	try {
		if (!reuse_field) {
			c.field_valid = false;
			compute_field(in, c.field, threads_for_pixels(static_cast<long long>(w) * h));
			c.field_key = field_key;
			c.field_valid = true;
		}
		compute_from_field(in, c.field, out, threads_for_pixels(static_cast<long long>(w) * h));
	} catch (const std::exception&) {
		// メモリ不足やスレッドを作れないとき。例外をAviUtl2に返さない
		log::warn(L"到達時間を計算できない（メモリ不足など）：%dx%d", w, h);
		c.valid = false;
		c.field_valid = false;
		return nullptr;
	}
	c.packed = std::move(out.packed);
	c.visible = out.visible;
	c.parts = std::move(out.parts);
	c.part_visible = std::move(out.part_visible);
	c.geom_half = std::move(out.geom_half);
	c.packed_gpu.reset();
	c.geom_gpu.reset();
	c.key = key;
	c.width = w;
	c.height = h;
	c.valid = true;
	const size_t total = settle_cache(d, c);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	const wchar_t* kind = s.source == ui::kSourcePoints		  ? L"点"
						  : s.source == ui::kSourceNoise	  ? L"ノイズ"
						  : s.source == ui::kSourceEdge		  ? L"辺"
						  : s.source == ui::kSourceBrightness ? L"明るさ"
															  : L"レイヤー";
	log::verbose(L"到達時間を計算%ls：%dx%d 始点=%ls%ls 形=%d 橋=%d%ls 線=%d 届いた=%d px Tの最大=%.1f 個別=%d %.1f ms",
			  reuse_field ? L"（始点から先だけ）" : L"", w, h, kind, out.moved ? L"（透明な点を近い所へ動かした）" : L"",
			  c.field.bridges.components, c.field.bridges.bridges,
			  s.parts_on ? (L" かたまり=" + std::to_wstring(c.parts.size())).c_str() : L"",
			  s.bridge_lines ? s.line_count : 0, out.fmm.known, out.fmm.t_max, v->object->index, ms);
	// 段階ごとの時間（S8の計測用）とキャッシュの量
	std::wstring detail;
	std::vector<std::pair<std::string, double>> all = reuse_field ? out.timings : c.field.timings;
	if (!reuse_field) all.insert(all.end(), out.timings.begin(), out.timings.end());
	for (const auto& [name, t] : all) {
		wchar_t buf[96];
		std::swprintf(buf, 96, L" %ls=%.1f", to_wide(name).c_str(), t);
		detail += buf;
	}
	log::verbose(L"  内訳(ms):%ls / キャッシュ %zu 個 %.1f MB（全体 %.1f MB）", detail.c_str(), d->arrival.size(),
			  d->cache_bytes / 1048576.0, total / 1048576.0);
	record.calculated = true;
	timer.end(kStageCalc);
	return &c;
}

// 透明な液体の後ろに見える絵（S13）。フレームバッファの写しと、この画像の px → 写しの px の変換
struct Backdrop {
	float matrix[4] = { 1, 0, 0, 1 };  // xx xy yx yy。画像の中心からの位置に掛ける
	float pos[2] = { 0, 0 };		   // 画像の中心が、写しのどこに来るか
};

// 位置は、画像出力の X・Y・拡大率・Z軸の回転・中心と、フィルタの相対設定から求める。
// X軸・Y軸の回転、Z、カメラ制御は入れない（docs/05 #45）。使えないときは false（透かすだけになる）
bool copy_backdrop(FILTER_PROC_VIDEO* v, EffectData* d, LPCWSTR name, Backdrop& out) {
	auto fail = [&](const wchar_t* why) {
		if (d->backdrop_state != 1) log::warn(L"液体の屈折：%ls。後ろは曲げずに、透かすだけにする", why);
		d->backdrop_state = 1;
		return false;
	};
	if (v->object->is_filter_object()) return fail(L"フィルタオブジェクトでは後ろの画面が無い");
	OBJECT_IMAGE_PARAM p{};
	if (!v->get_output_image_param || !v->get_output_image_param(nullptr, 0.0, &p, static_cast<int>(sizeof(p)))) return fail(L"オブジェクトの位置を読めない");
	if (!v->copy_image_resource(name, L"framebuffer")) return fail(L"後ろの画面を写せない");
	int bw = 0, bh = 0;
	if (!v->get_image_resource_size(name, &bw, &bh) || bw <= 0 || bh <= 0 || !v->scene || v->scene->width <= 0 || v->scene->height <= 0) {
		v->release_image_resource(name);
		return fail(L"後ろの画面の大きさを読めない");
	}
	double x = p.x, y = p.y, rz = p.rz, sx = p.sx, sy = p.sy, cx = p.cx, cy = p.cy;
	if (v->param) {
		x += v->param->x;
		y += v->param->y;
		rz += v->param->rz;
		sx *= v->param->sx;
		sy *= v->param->sy;
		cx += v->param->cx;
		cy += v->param->cy;
	}
	const double kx = static_cast<double>(bw) / v->scene->width, ky = static_cast<double>(bh) / v->scene->height;
	const double a = rz * 3.14159265358979323846 / 180.0, co = std::cos(a), si = std::sin(a);
	const double m[4] = { co * sx * kx, -si * sy * kx, si * sx * ky, co * sy * ky };
	for (int i = 0; i < 4; i++) out.matrix[i] = static_cast<float>(m[i]);
	out.pos[0] = static_cast<float>(bw * 0.5 + x * kx - (m[0] * cx + m[1] * cy));
	out.pos[1] = static_cast<float>(bh * 0.5 + y * ky - (m[2] * cx + m[3] * cy));
	if (d->backdrop_state != 2) {
		log::info(L"液体の屈折：後ろの画面を読んだ（%d×%d、シーン %d×%d、位置 %.1f, %.1f、拡大率 %.2f×%.2f、回転 %.1f、中心 %.1f, %.1f、グループ=%ls カメラ=%ls）",
				  bw, bh, v->scene->width, v->scene->height, x, y, sx, sy, rz, cx, cy, v->object->is_group_target() ? L"はい" : L"いいえ",
				  v->object->is_camera_target() ? L"はい" : L"いいえ");
		d->backdrop_state = 2;
	}
	return true;
}

// light_ps.hlsl の cbuffer と同じ並び（S13）
struct LightParams {
	float t_now, t_scale;
	int part_on, front_count;
	float wob_amp, wob_size, wob_time;
	uint32_t wob_seed;
	float bleed, bleed_size;
	uint32_t bleed_seed;
	int tint_mode;
	float tint[3], core_px;
	float tail_px, spark, spark_size, spark_time;
	uint32_t spark_seed;
	int front_row, unused[2];
	float fronts[kMaxBands][4];
};
static_assert(sizeof(LightParams) == 96 + kMaxBands * 16, "constant buffer size");

// 光る元 light から、3段のにじみと光の筋を作り、仕上げた絵 image の上に足して "object" に書く。
// 広いにじみほど小さい画像でぼかす（1/2〜1/8。元を平均しながら縮めるので、細い芯も消えない）
// run：シェーダーを動かす関数。made：あとで解放する画像の名前
template <typename Run>
bool add_light(FILTER_PROC_VIDEO* v, const Settings& s, std::vector<LPCWSTR>& made, Run&& run, LPCWSTR image, LPCWSTR light, LPCWSTR src, LPCWSTR none,
			   int w, int h) {
	struct Mip {
		LPCWSTR name;
		int scale;
	};
	auto create = [&](LPCWSTR name, int scale) {
		v->create_image_resource(name, nullptr, (w + scale - 1) / scale, (h + scale - 1) / scale);
		made.push_back(name);
		return name;
	};
	static const LPCWSTR kDown[4] = { nullptr, L"resource:af2_light_d2", L"resource:af2_light_d4", L"resource:af2_light_d8" };
	static const LPCWSTR kTemp[4] = { L"resource:af2_light_t1", L"resource:af2_light_t2", L"resource:af2_light_t4", L"resource:af2_light_t8" };
	bool temp_made[4] = {}, ok = true;
	// 光る元を縮めた物（1/2、1/4、1/8）。使う大きさまで作る
	int downs = 0;
	auto source_at = [&](int level) {
		for (; downs < level && ok; downs++) {
			LPCWSTR res[] = { downs == 0 ? light : kDown[downs] };
			ok = run(g_down_ps, static_cast<int>(sizeof(g_down_ps)), create(kDown[downs + 1], 2 << downs), res, 1, nullptr, 0, L"先端の光（縮小）");
		}
		return Mip{ level == 0 ? light : kDown[level], 1 << level };
	};
	struct BlurParams {
		int dir[2];
		float sigma, stride;
		int taps, keep_shape, unused[2];
	};
	// 元の大きさで半径 r px のぼかし。元を縮めた物から直接ぼかす
	auto blurred = [&](LPCWSTR name, double r) {
		int level = 0;
		while (level < 3 && r / (2 << level) >= 9.0) level++;
		const Mip from = source_at(level);
		if (!temp_made[level]) create(kTemp[level], from.scale);
		temp_made[level] = true;
		const double px = std::max(r / from.scale, 1.0);
		BlurParams bp{};
		bp.sigma = static_cast<float>(px / 3.0);
		bp.taps = std::clamp(static_cast<int>(std::ceil(px)), 1, 64);
		bp.stride = static_cast<float>(px / bp.taps);
		bp.dir[0] = 1;
		LPCWSTR r0[] = { from.name, none };
		ok = ok && run(g_blur_ps, static_cast<int>(sizeof(g_blur_ps)), kTemp[level], r0, 2, &bp, static_cast<int>(sizeof(bp)), L"先端の光（ぼかし）");
		bp.dir[0] = 0;
		bp.dir[1] = 1;
		LPCWSTR r1[] = { kTemp[level], none };
		ok = ok && run(g_blur_ps, static_cast<int>(sizeof(g_blur_ps)), create(name, from.scale), r1, 2, &bp, static_cast<int>(sizeof(bp)), L"先端の光（ぼかし）");
		return Mip{ name, from.scale };
	};
	const double radius[3] = { s.light.spread * 0.18, s.light.spread * 0.48, s.light.spread };
	const Mip halo[3] = { blurred(L"resource:af2_light_near", radius[0]), blurred(L"resource:af2_light_mid", radius[1]),
						  blurred(L"resource:af2_light_far", radius[2]) };
	Mip streak{ none, 1 };
	if (s.light.streak > 0.0) {
		const Mip from = source_at(s.light.streak_length > 200.0 ? 2 : 1);
		struct {
			float len, angle;
			int lines, unused;
		} p{ static_cast<float>(s.light.streak_length / from.scale), static_cast<float>(s.light.streak_angle * 3.14159265358979323846 / 180.0),
			 s.light.streak_lines, 0 };
		streak = Mip{ create(L"resource:af2_light_streak", from.scale), from.scale };
		LPCWSTR res[] = { from.name };
		ok = ok && run(g_streak_ps, static_cast<int>(sizeof(g_streak_ps)), streak.name, res, 1, &p, static_cast<int>(sizeof(p)), L"光の筋");
	}
	struct {
		float core[3], strength;
		float gain[4], scale[4];
		float spill, unused[3];
	} gp{};
	static_assert(sizeof(gp) == 64, "constant buffer size");
	gp.core[0] = s.light.core.r / 255.0f;
	gp.core[1] = s.light.core.g / 255.0f;
	gp.core[2] = s.light.core.b / 255.0f;
	gp.strength = static_cast<float>(s.light.amount);
	// 細い線をぼかすと、広いほど暗くなる（線の太さ ÷（標準偏差 × √2π））。それを戻し、広がりを変えても明るさが変わらないようにする
	const double line = s.light.width * 0.886 + 0.28 * s.light.tail / 4.0;
	const double level[3] = { 0.70, 0.50, 0.36 };
	for (int i = 0; i < 3; i++) {
		const double peak = std::min(line / (radius[i] / 3.0 * 2.5066), 1.0);
		gp.gain[i] = static_cast<float>(level[i] / peak);
		gp.scale[i] = static_cast<float>(halo[i].scale);
	}
	gp.gain[3] = static_cast<float>(s.light.streak * 0.35 * streak.scale);
	gp.scale[3] = static_cast<float>(streak.scale);
	gp.spill = static_cast<float>(s.light.spill);
	LPCWSTR res[] = { image, light, halo[0].name, halo[1].name, halo[2].name, streak.name, src };
	return ok && run(g_glow_ps, static_cast<int>(sizeof(g_glow_ps)), L"object", res, 7, &gp, static_cast<int>(sizeof(gp)), L"先端の光");
}

} // namespace

bool render(FILTER_PROC_VIDEO* v) {
	auto* d = static_cast<EffectData*>(v->userdata);
	if (!d) return false;
	int w = 0, h = 0;
	if (!v->get_image_resource_size(L"object", &w, &h) || w <= 0 || h <= 0) return false;
	const Settings s = read_settings();
	std::lock_guard<std::mutex> lock(d->mutex);
	FrameRecord record;
	record.fills = s.fill_count;
	StageTimer timer(record);

	// 1. 速度の表と、秒を t に直す関数（進行度・時間では「速度」欄の値で直す。決定事項）
	// 速度の表は速度モードだけで使う（進行度モードでは作らない。個別オブジェクトでパーツごとにトラックを読まないように）
	static const SpeedTable kNoTable;
	const SpeedTable& table = s.drive == ui::kDriveSpeed ? speed_table(v, d, s) : kNoTable;
	auto sec_to_t = [&](double sec) { return s.drive == ui::kDriveSpeed ? table.t_at_sec(sec) : sec * s.speed; };
	const FrameClock clock = make_clock(v, d, s, table);
	// オブジェクト毎の遅延：個別オブジェクトの順位（順番の設定。S9）× 遅延 だけ時間を遅らせて t を読む（Tは変わらない）
	const auto* obj = v->object;
	const double rank = obj->num > 1 ? char_rank(std::max(obj->index, 0), obj->num, static_cast<CharOrder>(s.char_order), s.char_seed) : 0.0;
	const double delay_sec = rank * s.char_delay;

	// 2. 入力のアルファ（と別レイヤー）→ キー → T
	// まだ始まっていない（1フレーム目、進行度0%、オブジェクト毎の遅延で待っている）なら、読み戻しも計算もしない
	const bool result_view = s.view == ui::kViewResult;
	const bool part_on = s.parts_on && s.view != ui::kViewSeeds;
	const bool map_base = s.composite == ui::kCompositeSpeedMap && s.output == ui::kOutputResult;
	const bool waiting = result_view && !map_base && !part_on && clock.now(delay_sec, 1.0).t <= 0.0;
	static const ArrivalCache kNoArrival;
	const ArrivalCache* found = &kNoArrival;
	ArrivalCache* cache = nullptr;
	if (!waiting) {
		cache = update_arrival(v, d, s, sec_to_t, w, h, record, timer);
		if (!cache) return false;
		found = cache;
	}
	const ArrivalCache& c = *found;

	// 3. 今の t
	// 進行度100%の t：見えている所の T の最大に、先端が柔らかい分（網点の幅・縁のぼかし・ゆらぎ・アンチエイリアス）と、
	// 先端の後ろで変わり続ける分（ゆがみ・水彩のたまり・つやの丸み・光の尾）を足す。
	// 足さないと、100%になった瞬間に残りの網点などが一気に埋まる（実機の動画。個別オブジェクトのパーツごとにカクつく）
	const double shift_px = s.wobble_amount + s.water.bleed;  // 先端を前後にずらす量
	const double settle_px = std::max({ s.warp.amount > 0.0 ? s.warp.width : 0.0, s.water.amount > 0.0 ? s.water.pool * 2.5 : 0.0,
										s.gloss.amount > 0.0 ? s.gloss.round : 0.0, s.light.amount > 0.0 ? s.light.reach() : 0.0 });
	const double soft_px = std::max(s.tip.width + s.edge_blur * 0.5, settle_px) + shift_px + 0.5;
	// かたまりごと（S12）は、かたまりの順位 × 遅延だけさらに遅れる。使わないときは時計が1つ
	struct PartNow {
		Now now;
		double full = 0.0;	// 進行度100%の t
		VisibleRange visible;
	};
	std::vector<PartNow> clocks;
	if (part_on && !c.part_visible.empty()) {
		const std::vector<double> ranks = part_ranks(c.parts, static_cast<PartOrder>(s.part_order), s.part_seed, w, h);
		for (size_t p = 0; p < c.parts.size(); p++) {
			PartNow n;
			n.visible = c.part_visible[p];
			n.full = static_cast<double>(n.visible.t_max) + soft_px;
			n.now = clock.now(delay_sec + ranks[p] * s.part_delay, n.full);
			clocks.push_back(n);
		}
	} else {
		PartNow n;
		n.visible = c.visible;
		n.full = static_cast<double>(c.visible.t_max) + soft_px;
		n.now = clock.now(delay_sec, n.full);
		clocks.push_back(n);
	}
	const Now now = clocks[0].now;	// かたまりごとでないときの今
	const double t_full = static_cast<double>(c.visible.t_max) + soft_px;
	const bool started = std::any_of(clocks.begin(), clocks.end(), [](const PartNow& n) { return n.now.t > 0.0; });
	record.t = now.t;
	record.t_full = clocks[0].full;
	record.all_reached = c.visible.all_reached;
	// 全部のかたまりで、先端が soft px より先まで通り過ぎたか
	auto passed = [&](double soft) {
		return std::all_of(clocks.begin(), clocks.end(), [&](const PartNow& n) {
			return bands_full({ Band{ static_cast<float>(n.now.t), -1e30f } }, n.visible, soft);
		});
	};

	// 描く塗りを決める。見えない塗り（始まっていない、上の塗りに全部隠れる）は描かない（src/core/fill_plan.h）
	// 順序の小さい方から（同じなら塗りの番号順）
	// t が0以下（1フレーム目、進行度0%、オブジェクト毎の遅延で始まる前）は何も塗らない。
	// 始点の半径の中は T = 0 なので、そのままだと1フレーム目に点が出てしまう
	std::vector<std::vector<Band>> bands[ui::kMaxFills];  // [塗り][かたまり]
	FillPlan plan;
	if (started) {
		std::vector<int> order;
		for (int k = 0; k < s.fill_count; k++) order.push_back(k);
		std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return s.fills[a].order < s.fills[b].order; });
		std::vector<PlanFill> fills;
		for (int k : order) {
			const auto& f = s.fills[k];
			PlanFill p;
			p.index = k;
			p.blend = static_cast<Blend>(f.blend);
			p.opacity = static_cast<float>(f.opacity);
			p.original = f.mode == ui::kFillOriginal;
			p.opaque = p.original || (f.mode == ui::kFillColor && f.color.a == 255) ||
					   (f.mode == ui::kFillGradient &&
						std::all_of(f.gradient.begin(), f.gradient.end(), [](const GradientStop& g) { return g.a >= 1.0f; }));
			// 先端から1になるまでの px。網点の先端では、縁のぼかしは使わない（render_ps.hlsl の band_cover）
			const double soft = (s.tip.width > 0.0f ? s.tip.width : std::max(s.edge_blur * 0.5, 0.5)) + shift_px;
			p.full = true;
			for (const PartNow& n : clocks) {
				// 帯を作るときの「秒 → t」。今の秒ちょうどは今の t（進行度100%で全部埋めるため）
				auto t_of_sec = [&](double sec) { return sec >= n.now.sec - 1e-9 ? n.now.t : clock.t_at(sec, n.full); };
				bands[k].push_back(make_bands(n.now.sec, f.start, f.end, f.repeat, f.duration, t_of_sec));
				const auto& b = bands[k].back();
				p.started = p.started || std::any_of(b.begin(), b.end(), [](const Band& x) { return x.t_start > -1e29f; });
				p.full = p.full && bands_full(b, n.visible, soft);
			}
			p.grow = f.grow;
			p.blur = f.blur;
			p.displace = f.displace;
			p.keep_shape = f.keep_shape;
			fills.push_back(p);
		}
		plan = plan_fills(fills, c.visible.all_reached);
	}
	// 先端の縁取り（S10）：先端がまだ形の中にあるときだけ
	const bool draw_line = started && s.line_width > 0.0 && s.line_opacity > 0.0 &&
						   !passed(s.line_width + std::max(s.edge_blur * 0.5, 0.5) + shift_px);
	// 塗りを重ねた後の見た目（S12）：水彩とつやは塗りがある間ずっと、ゆがみは先端が落ち着くまで
	const bool use_look = !plan.draw.empty() && (s.water.amount > 0.0 || s.gloss.amount > 0.0);
	const bool use_warp = started && s.warp.amount > 0.0 && !passed(s.warp.width);
	// 先端の光（S13）：光らせる先端を [行][かたまり] に並べる。まだ無い先端と、尾まで通り過ぎた先端は除く
	std::vector<std::vector<Band>> fronts;
	if (started && result_view && s.light.amount > 0.0 && s.output == ui::kOutputResult) {
		auto add_front = [&](auto&& t_of) {
			std::vector<Band> row;
			bool alive = false;
			for (size_t p = 0; p < clocks.size(); p++) {
				const Band b{ t_of(p), -1e30f };
				alive = alive || (b.t_start > -1e29f && !bands_full({ b }, clocks[p].visible, s.light.reach() + shift_px));
				row.push_back(b);
			}
			if (alive && static_cast<int>(fronts.size()) < kMaxBands) fronts.push_back(std::move(row));
		};
		if (s.light.front == ui::kFrontNow) {
			add_front([&](size_t p) { return clocks[p].now.t > 0.0 ? static_cast<float>(clocks[p].now.t) : -1e30f; });
		} else {
			for (int k = 0; k < s.fill_count; k++) {
				if (s.light.front != ui::kFrontAll && s.light.front != ui::kFrontFill1 + k) continue;
				for (size_t b = 0; b < bands[k][0].size(); b++) add_front([&](size_t p) { return bands[k][p][b].t_start; });
			}
		}
	}
	const bool draw_light = !fronts.empty();
	// 元画像の塗りが全部を覆っていて、ほかに足す物が無ければ、元画像のまま（GPU で何もしない）
	if (result_view && plan.source_only && !draw_line && !draw_light && !use_look && !use_warp && s.output == ui::kOutputResult &&
		s.composite == ui::kCompositeNone && !s.preview_input) {
		timer.end(kStagePlan);
		record.as_is = true;
		g_frame_stats.add(record);
		return true;
	}

	// 塗られた秒の表と、塗り1〜5のグラデーション。使う塗りがあるときだけ作って送る
	constexpr int kTableN = 1024, kGradN = 256, kTableRows = 1 + ui::kMaxFills;
	SecTable sec_table;
	std::vector<uint16_t> table_data;
	for (int k : plan.draw) {
		if (!result_view || s.fills[k].mode != ui::kFillGradient) continue;
		if (table_data.empty()) table_data.resize(static_cast<size_t>(kTableN) * kTableRows * 4, 0);
		if (s.fills[k].mapping != ui::kMapFit && sec_table.sec.empty()) {
			build_sec_table([&](double t) { return clock.sec_at(t, t_full); }, c.packed.scale, kTableN, sec_table);
			for (int i = 0; i < kTableN; i++) {
				uint16_t* p = &table_data[static_cast<size_t>(i) * 4];
				split_half(sec_table.sec[static_cast<size_t>(i)] / sec_table.sec_scale, p[0], p[1]);
				p[3] = float_to_half(1.0f);
			}
		}
		std::vector<float> grad;
		build_gradient_lut(s.fills[k].gradient, kGradN, grad);
		for (int i = 0; i < kTableN; i++) {
			uint16_t* q = &table_data[(static_cast<size_t>(kTableN) * (1 + k) + i) * 4];
			const float* g = &grad[static_cast<size_t>(std::min(i, kGradN - 1)) * 4];
			for (int j = 0; j < 4; j++) q[j] = float_to_half(g[j]);
		}
	}

	// かたまりごとの表（S12。src/core/parts.h）：今の秒と t、描く塗りの帯、縁取りの帯
	std::vector<uint16_t> part_table;
	int part_rows = 0, part_row[ui::kMaxFills] = {}, line_row = 0, front_row = 0;
	double part_sec_scale = 1.0;
	if (part_on) {
		std::vector<PartClock> heads;
		for (const PartNow& n : clocks) {
			PartClock pc;
			pc.sec = n.now.sec;
			pc.t = n.now.t;
			pc.t_min = n.visible.t_min;
			pc.t_max = n.visible.t_max;
			// 秒の表は画像全体の100%で作ってあるので、かたまりの100%に合わせて T を伸ばす
			pc.sec_k = clock.per_full ? t_full / n.full : 1.0;
			heads.push_back(pc);
			part_sec_scale = std::max(part_sec_scale, std::abs(n.now.sec));
		}
		std::vector<std::vector<Band>> rows;
		for (int k : plan.draw) {
			part_row[k] = kPartHeadRows + static_cast<int>(rows.size());
			const size_t count = bands[k][0].size();
			for (size_t b = 0; b < count; b++) {
				rows.emplace_back();
				for (const auto& part_bands : bands[k]) rows.back().push_back(part_bands[b]);
			}
		}
		line_row = kPartHeadRows + static_cast<int>(rows.size());
		if (draw_line) {
			rows.emplace_back();
			for (const PartNow& n : clocks) rows.back().push_back(Band{ n.now.t > 0.0 ? static_cast<float>(n.now.t) : -1e30f, -1e30f });
		}
		front_row = kPartHeadRows + static_cast<int>(rows.size());
		rows.insert(rows.end(), fronts.begin(), fronts.end());
		build_part_table(heads, rows, c.packed.scale, part_sec_scale, part_table);
		part_rows = kPartHeadRows + static_cast<int>(rows.size());
	}

	// 4. GPU：塗りごとに描く → ぼかし → 合成。最後に下地の上に置く
	const LPCWSTR kSrc = L"resource:af2_src";
	const LPCWSTR kArrival = L"resource:af2_arrival";
	const LPCWSTR kTable = L"resource:af2_table";
	const LPCWSTR kGeom = L"resource:af2_geom";
	const LPCWSTR kParts = L"resource:af2_parts";
	const LPCWSTR kSpeedMap = L"resource:af2_speed_map";
	const LPCWSTR kFillLayer = L"resource:af2_fill_layer";
	const LPCWSTR kBackdrop = L"resource:af2_backdrop";
	const LPCWSTR kNone = L"resource:af2_none";	 // 使わない所に渡す1×1の透明
	const LPCWSTR kWork[5] = { L"resource:af2_work0", L"resource:af2_work1", L"resource:af2_work2", L"resource:af2_work3", L"resource:af2_work4" };
	std::vector<LPCWSTR> made;
	auto release_all = [&]() {
		for (LPCWSTR r : made) v->release_image_resource(r);
	};
	auto copy_object = [&](LPCWSTR name) {
		if (!v->copy_image_resource(name, L"object")) return false;
		made.push_back(name);
		return true;
	};
	auto upload = [&](LPCWSTR name, const uint16_t* data, int width, int height) {
		if (!v->set_image_resource_data(name, data, width, height, width * 8, INPUT_PIXEL_FORMAT::HF64)) return false;
		made.push_back(name);
		return true;
	};
	if (!copy_object(kSrc)) {
		log::warn(L"描画：元画像のコピーに失敗");
		return false;
	}
	static const uint16_t kClear[4] = { 0, 0, 0, 0 };
	// 確認表示では中身を入れ替えて送る
	std::vector<uint16_t> swapped;
	const size_t n_px = static_cast<size_t>(w) * h;
	if (s.view == ui::kViewSpeedMap) {
		// B（F）を速度マップに（マップが無いときは1＝白）
		swapped = c.packed.data;
		const uint16_t one = float_to_half(1.0f);
		for (size_t i = 0; i < n_px; i++) swapped[i * 4 + 2] = c.field.map_half.empty() ? one : c.field.map_half[i];
	} else if (s.view == ui::kViewBorders && c.field.shape_half.size() == n_px) {
		// R = 形、G = 橋
		swapped = c.packed.data;
		for (size_t i = 0; i < n_px; i++) {
			swapped[i * 4 + 0] = c.field.shape_half[i];
			swapped[i * 4 + 1] = c.field.bridge_half[i];
		}
	}
	// 下地が速度マップのとき：A に速度マップを入れた画像を、仕上げにだけ渡す
	std::vector<uint16_t> speed_map;
	if (result_view && map_base) {
		speed_map.resize(n_px * 4);
		const uint16_t one = float_to_half(1.0f);
		for (size_t i = 0; i < n_px; i++) speed_map[i * 4 + 3] = c.field.map_half.empty() ? one : c.field.map_half[i];
	}
	// T と形は、同じ物なら GPU に置いた物を使う（gpu_cache.h）
	auto upload_cached = [&](LPCWSTR name, const std::vector<uint16_t>& data, gpu::CachedTexture& texture) {
		if (!gpu::send_cached(v, name, data, w, h, texture)) return false;
		made.push_back(name);
		return true;
	};
	// 何も塗らないとき（始まる前、オブジェクト毎の遅延で待っている物）は、T も形も読まない
	const bool need_arrival = cache && (!result_view || !plan.draw.empty() || draw_line || draw_light);
	const bool has_geom = need_arrival && c.geom_half.size() == n_px * 4;
	const LPCWSTR arrival_res = need_arrival ? kArrival : kNone;
	const LPCWSTR table_res = table_data.empty() ? kNone : kTable;
	const LPCWSTR geom_res = has_geom ? kGeom : kNone;
	const LPCWSTR parts_res = part_table.empty() ? kNone : kParts;
	timer.end(kStagePlan);
	if (!upload(kNone, kClear, 1, 1) ||
		(need_arrival && !(swapped.empty() ? upload_cached(kArrival, c.packed.data, cache->packed_gpu) : upload(kArrival, swapped.data(), w, h))) ||
		(!table_data.empty() && !upload(kTable, table_data.data(), kTableN, kTableRows)) ||
		(!part_table.empty() && !upload(kParts, part_table.data(), static_cast<int>(clocks.size()), part_rows)) ||
		(!speed_map.empty() && !upload(kSpeedMap, speed_map.data(), w, h)) ||
		(has_geom && !upload_cached(kGeom, c.geom_half, cache->geom_gpu))) {
		log::warn(L"描画：T・表・形の送信に失敗");
		release_all();
		return false;
	}
	timer.end(kStageSend);

	// render_ps.hlsl の cbuffer と同じ並び（16バイトずつ）
	struct RenderParams {
		float t_now, t_scale, t_vis_max;
		int view;
		int antialias, fill_mode, mapping, band_count;
		float color[4];
		float now_sec, duration, sec_scale, t_min;
		float edge_blur;
		int table_n, grad_n, grad_row;
		float grow, displace, displace_size;
		uint32_t seed;
		int keep_shape;
		float wob_amp, wob_size, wob_time;
		uint32_t wob_seed;
		int tile, tip_pattern;
		float line_width;
		float tip_width, tip_size, tip_cos, tip_sin;
		int part_on, part_row;
		float part_sec, bleed;
		float bleed_size;
		uint32_t bleed_seed;
		int unused[2];
		float bands[kMaxBands][4];
	};
	static_assert(sizeof(RenderParams) == 176 + kMaxBands * 16, "constant buffer size");
	auto set_bands = [](RenderParams& rp, const std::vector<Band>& list) {
		rp.band_count = static_cast<int>(list.size());
		for (size_t i = 0; i < list.size(); i++) {
			rp.bands[i][0] = list[i].t_start;
			rp.bands[i][1] = list[i].t_end;
		}
	};
	auto render_params = [&](int k, int view) {
		const auto& f = s.fills[k];
		RenderParams rp{};
		rp.t_now = static_cast<float>(now.t);
		rp.t_scale = c.packed.scale;
		rp.t_vis_max = c.visible.t_max;
		rp.view = view;
		rp.antialias = s.antialias ? 1 : 0;
		rp.fill_mode = f.mode;
		rp.mapping = f.mapping;
		// かたまりごとのときは、帯の数だけ使う（帯の値は表から読む）
		if (!bands[k].empty()) set_bands(rp, bands[k][0]);
		rp.color[0] = f.color.r / 255.0f;
		rp.color[1] = f.color.g / 255.0f;
		rp.color[2] = f.color.b / 255.0f;
		rp.color[3] = f.color.a / 255.0f;
		rp.now_sec = static_cast<float>(now.sec);
		rp.duration = static_cast<float>(f.duration);
		rp.sec_scale = sec_table.sec_scale;
		rp.t_min = c.visible.t_min;
		rp.edge_blur = static_cast<float>(s.edge_blur);
		rp.table_n = kTableN;
		rp.grad_n = kGradN;
		rp.grad_row = 1 + k;
		rp.grow = static_cast<float>(f.grow);
		rp.displace = static_cast<float>(f.displace);
		rp.displace_size = static_cast<float>(f.displace_size);
		rp.seed = f.seed;
		rp.keep_shape = f.keep_shape ? 1 : 0;
		rp.wob_amp = static_cast<float>(s.wobble_amount);
		rp.wob_size = static_cast<float>(s.wobble_size);
		rp.wob_time = static_cast<float>(now.sec * s.wobble_speed);
		rp.wob_seed = s.wobble_seed;
		rp.tile = f.tile ? 1 : 0;
		rp.tip_pattern = static_cast<int>(s.tip.pattern);
		rp.tip_width = s.tip.width;
		rp.tip_size = s.tip.size;
		rp.tip_cos = std::cos(s.tip.angle_deg * 3.14159265f / 180.0f);
		rp.tip_sin = std::sin(s.tip.angle_deg * 3.14159265f / 180.0f);
		rp.part_on = part_on ? 1 : 0;
		rp.part_row = part_row[k];
		rp.part_sec = static_cast<float>(part_sec_scale);
		rp.bleed = static_cast<float>(s.water.bleed);
		rp.bleed_size = static_cast<float>(s.water.size);
		rp.bleed_seed = s.water.seed;
		return rp;
	};
	// 塗り方「レイヤー」の画像（S9）。使わない塗りと読めないときは1×1の透明
	bool fill_layer_made = false;
	auto fill_layer_of = [&](int k) -> LPCWSTR {
		const auto& f = s.fills[k];
		if (f.mode != ui::kFillLayer || f.layer <= 0) return kNone;
		if (fill_layer_made) v->release_image_resource(kFillLayer);
		wchar_t name[32];
		std::swprintf(name, 32, L"layer:%d", f.layer - 1);	// 0始まり（docs/05 #12）
		fill_layer_made = v->copy_image_resource(kFillLayer, name);
		const int state = fill_layer_made ? 1 : 0;
		if (d->last_fill_layer[k] != f.layer || d->last_fill_layer_state[k] != state) {
			d->last_fill_layer[k] = f.layer;
			d->last_fill_layer_state[k] = state;
			if (fill_layer_made) log::info(L"塗り%dのレイヤー%d（\"%ls\"）を読んだ", k + 1, f.layer, name);
			else log::warn(L"塗り%dのレイヤー%d（\"%ls\"）を読めない", k + 1, f.layer, name);
		}
		return fill_layer_made ? kFillLayer : kNone;
	};
	auto run = [&](const BYTE* code, int size, LPCWSTR target, LPCWSTR* res, int n, void* params, int params_size, const wchar_t* what) {
		const bool ok = v->exec_pixelshader_data(code, size, target, res, n, params, params_size, nullptr, nullptr);
		if (!ok) log::warn(L"描画：シェーダーの実行に失敗（%ls）", what);
		return ok;
	};
	auto render_fill = [&](RenderParams& rp, LPCWSTR layer, LPCWSTR target, const wchar_t* what) {
		LPCWSTR res[] = { kSrc, arrival_res, table_res, geom_res, layer, parts_res };
		return run(g_render_ps, static_cast<int>(sizeof(g_render_ps)), target, res, 6, &rp, static_cast<int>(sizeof(rp)), what);
	};

	// 確認表示：塗り1の設定で1回だけ描く
	if (!result_view) {
		const int view = s.view == ui::kViewArrival ? 1 : s.view == ui::kViewSeeds ? 2 : s.view == ui::kViewSpeedMap ? 3 : 4;
		RenderParams rp = render_params(0, view);
		const bool ok = render_fill(rp, kNone, L"object", L"確認表示");
		release_all();
		return ok;
	}

	// 作業用の画像。使うときに作る（1つ目の塗りだけなら1枚、重ねるときは3枚、ぼかすときは1枚足す）。
	// どれもシェーダーで全部の画素を書くので、最初の中身はいらない
	constexpr int kBlurWork = 4;
	bool work_made[5] = {};
	auto work = [&](int i) -> LPCWSTR {
		if (!work_made[i]) {
			v->create_image_resource(kWork[i], nullptr, w, h);
			made.push_back(kWork[i]);
			work_made[i] = true;
		}
		return kWork[i];
	};
	struct BlurParams {
		int dir[2];
		float sigma, stride;
		int taps, keep_shape, unused[2];
	};
	static_assert(sizeof(BlurParams) == 32, "constant buffer size");
	struct CompositeParams {
		int mode;
		float opacity;
		int first, unused;
	};
	static_assert(sizeof(CompositeParams) == 16, "constant buffer size");
	// 半径 = ぼかし（3σ）。大きいときは片側64個に間引く。image を横・縦の順にぼかす
	auto blur_image = [&](LPCWSTR image, double radius, bool keep_shape, const wchar_t* what) {
		BlurParams bp{};
		bp.sigma = static_cast<float>(radius / 3.0);
		bp.taps = std::clamp(static_cast<int>(std::ceil(radius)), 1, 64);
		bp.stride = static_cast<float>(radius / bp.taps);
		bp.keep_shape = keep_shape ? 1 : 0;
		LPCWSTR r0[] = { image, kSrc };
		bp.dir[0] = 1;
		bp.dir[1] = 0;
		if (!run(g_blur_ps, static_cast<int>(sizeof(g_blur_ps)), work(kBlurWork), r0, 2, &bp, static_cast<int>(sizeof(bp)), what)) return false;
		LPCWSTR r1[] = { work(kBlurWork), kSrc };
		bp.dir[0] = 0;
		bp.dir[1] = 1;
		return run(g_blur_ps, static_cast<int>(sizeof(g_blur_ps)), image, r1, 2, &bp, static_cast<int>(sizeof(bp)), what);
	};
	int acc = -1;  // 今までの重ねが入っている作業用の画像（−1 = まだ何も無い）
	// 形の外に出る塗り（形を保たない拡大・ぼかし・ディスプレイスと、縁取りの光）だけの重ね。
	// 縁のピクセルの、形の外の分に使う（final_ps.hlsl）。無ければ −1、全部が形の外に出るなら acc と同じ番号
	int spill = -1;
	auto free_work = [&](int other) {	 // acc・spill・other のどれでもない物（多くても4枚目で見つかる）
		for (int i = 0;; i++)
			if (i != acc && i != spill && i != other) return i;
	};
	// 作業用の画像 layer（−1 = 透明）を、重ね stack に足す
	auto add_to = [&](int& stack, int layer, int mode, double opacity, const wchar_t* what) {
		if (stack < 0 && opacity >= 1.0) {
			stack = layer;	 // 下が何も無く、不透明度100%なら、合成の結果は同じ絵（plan が下の無いシルエット・ステンシルを外している）
			return true;
		}
		const int target = free_work(layer);
		CompositeParams cp{ mode, static_cast<float>(opacity), stack < 0 ? 1 : 0, 0 };
		LPCWSTR res[] = { stack < 0 ? kNone : kWork[stack], layer < 0 ? kNone : kWork[layer] };
		const bool done = run(g_composite_ps, static_cast<int>(sizeof(g_composite_ps)), work(target), res, 2, &cp, static_cast<int>(sizeof(cp)), what);
		stack = target;
		return done;
	};
	// layer を今までの重ねに足す。outside：形の外に出る物
	auto add_layer = [&](int layer, int mode, double opacity, bool outside, const wchar_t* what) {
		const bool same = outside && spill == acc;
		if (!add_to(acc, layer, mode, opacity, what)) return false;
		if (same) {
			spill = acc;
			return true;
		}
		// 形の外では、シルエット・ステンシルの下に何も無ければ何も残らない
		const bool erase = mode == ui::kBlendSilhouette || mode == ui::kBlendStencil;
		if (outside && !(erase && spill < 0)) return add_to(spill, layer, mode, opacity, what);
		// 形の中だけのステンシルは、形の外では全部を消す（acc に足したあとなので、layer の画像は使い回してよい）
		if (!outside && mode == ui::kBlendStencil && spill >= 0) return add_to(spill, -1, mode, opacity, what);
		return true;
	};
	bool ok = true;
	for (int k : plan.draw) {
		const auto& f = s.fills[k];
		const int layer = free_work(-1);
		RenderParams rp = render_params(k, 0);
		ok = render_fill(rp, fill_layer_of(k), work(layer), L"塗り") && (f.blur <= 0.0 || blur_image(kWork[layer], f.blur, f.keep_shape, L"ぼかし")) &&
			 add_layer(layer, f.blend, f.opacity, !f.keep_shape && (f.grow > 0.0 || f.blur > 0.0 || f.displace > 0.0), L"合成");
		if (!ok) break;
	}

	// surface.hlsli の cbuffer と同じ並び（S12。水彩・つや・ゆがみ）
	struct SurfaceParams {
		float t_now, t_scale;
		int part_on;
		float gloss;
		float wob_amp, wob_size, wob_time;
		uint32_t wob_seed;
		float bleed, bleed_size;
		uint32_t bleed_seed;
		float water;
		float pool, mottle, round_px, shine;
		float light[3], warp_amp;
		float warp_width, warp_size, warp_time;
		uint32_t warp_seed;
		float clear, refract;
		int bg_on, unused;
		float bg_matrix[4], bg_pos[2];
		float unused2[2];
	};
	static_assert(sizeof(SurfaceParams) == 144, "constant buffer size");
	SurfaceParams sp{};
	if (use_look || use_warp) {
		sp.t_now = static_cast<float>(now.t);
		sp.t_scale = c.packed.scale;
		sp.part_on = part_on ? 1 : 0;
		sp.gloss = static_cast<float>(s.gloss.amount);
		sp.wob_amp = static_cast<float>(s.wobble_amount);
		sp.wob_size = static_cast<float>(s.wobble_size);
		sp.wob_time = static_cast<float>(now.sec * s.wobble_speed);
		sp.wob_seed = s.wobble_seed;
		sp.bleed = static_cast<float>(s.water.bleed);
		sp.bleed_size = static_cast<float>(s.water.size);
		sp.bleed_seed = s.water.seed;
		sp.water = static_cast<float>(s.water.amount);
		sp.pool = static_cast<float>(s.water.pool);
		sp.mottle = static_cast<float>(s.water.mottle);
		sp.round_px = static_cast<float>(s.gloss.round);
		sp.shine = static_cast<float>(s.gloss.shine);
		// 光は画面の「向き」の方から、斜め手前に当てる（0° = 右、90° = 下）
		const double rad = s.gloss.angle * 3.14159265358979323846 / 180.0;
		sp.light[0] = static_cast<float>(std::cos(rad) * 0.75);
		sp.light[1] = static_cast<float>(std::sin(rad) * 0.75);
		sp.light[2] = static_cast<float>(std::sqrt(1.0 - 0.75 * 0.75));
		sp.warp_amp = static_cast<float>(s.warp.amount);
		sp.warp_width = static_cast<float>(s.warp.width);
		sp.warp_size = static_cast<float>(s.warp.size);
		sp.warp_time = static_cast<float>(now.sec * s.warp.speed);
		sp.warp_seed = s.warp.seed;
		sp.clear = static_cast<float>(s.gloss.clear);
		sp.refract = static_cast<float>(s.gloss.refract);
	}
	auto run_surface = [&](const BYTE* code, int size, int target, LPCWSTR* res, int n, const wchar_t* what) {
		return run(code, size, work(target), res, n, &sp, static_cast<int>(sizeof(sp)), what);
	};
	if (ok && use_look && acc >= 0) {
		LPCWSTR slope = kNone;
		int slope_work = -1;
		if (s.gloss.amount > 0.0) {
			// 盛り上がりの傾き → ならす（丸みの尾根の筋を消す）
			slope_work = free_work(-1);
			LPCWSTR res[] = { arrival_res, geom_res, parts_res };
			ok = run_surface(g_slope_ps, static_cast<int>(sizeof(g_slope_ps)), slope_work, res, 3, L"つや") &&
				 blur_image(kWork[slope_work], 2.0 + s.gloss.round * 0.2, false, L"つや");
			slope = kWork[slope_work];
		}
		// 透明な液体の屈折：後ろの画面を写して、ずらして読む（S13）
		LPCWSTR back = kNone;
		if (s.gloss.amount > 0.0 && s.gloss.clear > 0.0 && s.gloss.refract != 0.0 && s.gloss.back == ui::kBackScreen) {
			Backdrop b;
			if (copy_backdrop(v, d, kBackdrop, b)) {
				made.push_back(kBackdrop);
				back = kBackdrop;
				sp.bg_on = 1;
				std::copy(b.matrix, b.matrix + 4, sp.bg_matrix);
				std::copy(b.pos, b.pos + 2, sp.bg_pos);
			}
		}
		auto look = [&](int& stack) {
			const int target = free_work(slope_work);
			LPCWSTR res[] = { kWork[stack], arrival_res, geom_res, slope, parts_res, back };
			ok = ok && run_surface(g_look_ps, static_cast<int>(sizeof(g_look_ps)), target, res, 6, L"水彩・液体");
			if (ok) stack = target;
		};
		const bool same = spill == acc;
		if (spill >= 0 && !same) look(spill);
		look(acc);
		if (same) spill = acc;
	}
	if (ok && draw_line) {
		// 今の先端に幅 px の線（単色、帯は今の t だけ）。形の外には出さない。光はぼかして加算で重ねる
		RenderParams rp = render_params(0, 0);
		rp.fill_mode = ui::kFillColor;
		rp.color[0] = s.line_color.r / 255.0f;
		rp.color[1] = s.line_color.g / 255.0f;
		rp.color[2] = s.line_color.b / 255.0f;
		rp.color[3] = s.line_color.a / 255.0f;
		set_bands(rp, { Band{ static_cast<float>(now.t), -1e30f } });
		rp.part_row = line_row;
		rp.grow = 0.0f;
		rp.displace = 0.0f;
		rp.keep_shape = 1;
		rp.tip_width = 0.0f;
		rp.line_width = static_cast<float>(s.line_width);
		const int layer = free_work(-1);
		ok = render_fill(rp, kNone, work(layer), L"縁取り") && add_layer(layer, ui::kBlendNormal, s.line_opacity, false, L"縁取り");
		if (ok && s.line_glow > 0.0) {
			// 線の絵が今の重ねそのもの（塗りが無い）なら、ぼかすと線まで消えるので描き直す
			const int glow = acc == layer ? free_work(-1) : layer;
			if (glow != layer) ok = render_fill(rp, kNone, work(glow), L"縁取り");
			ok = ok && blur_image(kWork[glow], s.line_glow, false, L"縁取りの光") && add_layer(glow, ui::kBlendAdd, s.line_opacity, true, L"縁取りの光");
		}
	}
	if (fill_layer_made) v->release_image_resource(kFillLayer);
	struct FinalParams {
		int composite, has_fill, preview, has_spill;
		int output, ready, unused[2];
	};
	static_assert(sizeof(FinalParams) == 32, "constant buffer size");
	auto run_final = [&](LPCWSTR target, FinalParams fp) {
		LPCWSTR res[] = { acc < 0 ? kNone : kWork[acc], kSrc, speed_map.empty() ? kNone : kSpeedMap, spill < 0 ? kNone : kWork[spill] };	// 塗りが無ければ t0 は読まない
		return run(g_final_ps, static_cast<int>(sizeof(g_final_ps)), target, res, 4, &fp, static_cast<int>(sizeof(fp)), L"仕上げ");
	};
	bool ready = false;
	if (ok && use_warp && acc >= 0 && has_geom) {
		// 先端のゆがみ：縁のアルファまで掛けた絵を作ってから、ずらして読む
		const int whole = free_work(-1);
		ok = run_final(work(whole), FinalParams{ ui::kCompositeNone, 1, 0, spill >= 0 ? 1 : 0, ui::kOutputResult, 0, { 0, 0 } });
		if (ok) {
			acc = whole;
			const int target = free_work(-1);
			LPCWSTR res[] = { kWork[acc], arrival_res, geom_res, parts_res };
			ok = run_surface(g_warp_ps, static_cast<int>(sizeof(g_warp_ps)), target, res, 4, L"ゆがみ");
			if (ok) acc = target;
			ready = ok;
		}
	}
	const FinalParams last{ s.composite, ok && acc >= 0 ? 1 : 0, s.preview_input ? 1 : 0, spill >= 0 ? 1 : 0, s.output, ready ? 1 : 0, { 0, 0 } };
	bool ok2 = false;
	if (ok && draw_light) {
		// 先端の光（S13）は、仕上げた絵の上に足す（縁のアルファを掛けると、形の縁で光が切れて見えるため）
		LightParams lp{};
		lp.t_now = static_cast<float>(now.t);
		lp.t_scale = c.packed.scale;
		lp.part_on = part_on ? 1 : 0;
		lp.front_count = static_cast<int>(fronts.size());
		lp.wob_amp = static_cast<float>(s.wobble_amount);
		lp.wob_size = static_cast<float>(s.wobble_size);
		lp.wob_time = static_cast<float>(now.sec * s.wobble_speed);
		lp.wob_seed = s.wobble_seed;
		lp.bleed = static_cast<float>(s.water.bleed);
		lp.bleed_size = static_cast<float>(s.water.size);
		lp.bleed_seed = s.water.seed;
		lp.tint_mode = s.light.tint == ui::kTintFill && acc >= 0 ? 1 : 0;
		lp.tint[0] = s.light.color.r / 255.0f;
		lp.tint[1] = s.light.color.g / 255.0f;
		lp.tint[2] = s.light.color.b / 255.0f;
		lp.core_px = static_cast<float>(s.light.width);
		lp.tail_px = static_cast<float>(s.light.tail);
		lp.spark = static_cast<float>(s.light.spark);
		lp.spark_size = static_cast<float>(s.light.spark_size);
		lp.spark_time = static_cast<float>(now.sec * s.light.spark_speed);
		lp.spark_seed = s.light.seed;
		lp.front_row = front_row;
		for (size_t k = 0; k < fronts.size(); k++) lp.fronts[k][0] = fronts[k][0].t_start;
		const LPCWSTR kLight = L"resource:af2_light", kWarped = L"resource:af2_light_warped";
		v->create_image_resource(kLight, nullptr, w, h);
		made.push_back(kLight);
		LPCWSTR lres[] = { lp.tint_mode ? kWork[acc] : kNone, kSrc, arrival_res, parts_res };
		ok = run(g_light_ps, static_cast<int>(sizeof(g_light_ps)), kLight, lres, 4, &lp, static_cast<int>(sizeof(lp)), L"先端の光");
		LPCWSTR light = kLight;
		if (ok && ready) {
			// 絵と同じだけ、光もゆがませる
			v->create_image_resource(kWarped, nullptr, w, h);
			made.push_back(kWarped);
			LPCWSTR wres[] = { kLight, arrival_res, geom_res, parts_res };
			ok = run(g_warp_ps, static_cast<int>(sizeof(g_warp_ps)), kWarped, wres, 4, &sp, static_cast<int>(sizeof(sp)), L"先端の光");
			light = kWarped;
		}
		const int whole = free_work(-1);
		ok = ok && run_final(work(whole), last) && add_light(v, s, made, run, kWork[whole], light, kSrc, kNone, w, h);
		if (ok) ok2 = true;
	}
	if (!ok2) ok2 = run_final(L"object", last);
	release_all();
	timer.end(kStageDraw);
	record.drawn = static_cast<int>(plan.draw.size());
	record.waiting = waiting;
	g_frame_stats.add(record);
	return ok && ok2;
}

} // namespace af2::engine
