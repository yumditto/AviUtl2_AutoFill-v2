// 1フレームの塗り（docs/01_構成案.md 2章）
//   1. 速度の積み上げ表（中間点つきの速度を台形で足す）
//   2. 入力のアルファから F を作り、T を計算する（キャッシュがあれば使う）
//   3. 今の t（速度モード：表から、進行度モード：見えている所の T の最大 × 進行度。進行度が動くときは進行度の時間表から）
//   4. GPU：T を16bit×2に分けて送り、塗る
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
#include "core/fill.h"
#include "core/fill_plan.h"
#include "core/half.h"
#include "core/hash.h"
#include "core/image.h"
#include "core/loop_time.h"
#include "core/parallel.h"
#include "core/pipeline.h"
#include "core/speed_table.h"
#include "effect_data.h"
#include "gpu_cache.h"
#include "items.h"
#include "log.h"
#include "shaders/blur_ps.h"
#include "shaders/composite_ps.h"
#include "shaders/final_ps.h"
#include "shaders/render_ps.h"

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
		log::info(L"[AutoFill2] %lsを読むフレーム番号：%ls（今のフレーム=%d、開始フレーム=%d、オブジェクト基準で%.3f、シーン基準で%.3f、今の値%.3f）",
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
		log::info(L"[AutoFill2] 速度の表を作った：%d フレーム、最後の t=%.1f", static_cast<int>(speeds.size()),
				  d->speed.table.values().back());
	} else {
		d->speed.table.build_constant(s.speed, fps, s.exposure, frames + 1);
		d->speed.from_track = false;
		log::warn(L"[AutoFill2] 速度をフレームごとに読めないので、今の値 %.1f で一定として表を作った", s.speed);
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
			log::info(L"[AutoFill2] 進行度の表を作った：%d フレーム（%ls）", static_cast<int>(pc.timeline.values().size()),
					  pc.timeline.animated() ? L"動きあり" : L"動きなし");
		else
			log::warn(L"[AutoFill2] 進行度をフレームごとに読めないので、塗り2〜5の開始などは前の動きで計算する");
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
	const size_t bytes = (current.packed.data.size() + current.geom_half.size()) * sizeof(uint16_t) + field_bytes(current.field);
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
		if (ok) log::info(L"[AutoFill2] %ls：レイヤー%d（\"%ls\"）を読んだ（%dx%d）", label, layer, name, lw, lh);
		else log::warn(L"[AutoFill2] %ls：レイヤー%d（\"%ls\"）を読めない", label, layer, name);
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

// 描画1回の時間の内訳（遅い所を実機のログで見つけるため）。同じ物が続くとうるさいので、間をあけて平均を出す
enum FrameStage { kStageRead = 0, kStageCalc, kStagePlan, kStageSend, kStageDraw, kStageCount };
class FrameStats {
public:
	void add(const double (&ms)[kStageCount], int drawn, int fills) {
		using Clock = std::chrono::steady_clock;
		std::lock_guard<std::mutex> lock(mutex_);
		const auto now = Clock::now();
		if (count_ == 0 && lines_ == 0) next_ = now + std::chrono::seconds(5);
		for (int i = 0; i < kStageCount; i++) sum_[i] += ms[i];
		drawn_ += drawn;
		fills_ += fills;
		count_++;
		if (now < next_) return;
		const double k = 1.0 / count_;
		double total = 0.0;
		for (double s : sum_) total += s * k;
		log::info(L"[AutoFill2] 描画の平均（%d 回）：%.2f ms（読み戻し=%.2f 到達時間=%.2f 準備=%.2f 送る=%.2f 描く=%.2f）、描いた塗り %d / %d",
				  count_, total, sum_[kStageRead] * k, sum_[kStageCalc] * k, sum_[kStagePlan] * k, sum_[kStageSend] * k, sum_[kStageDraw] * k,
				  drawn_, fills_);
		for (double& s : sum_) s = 0.0;
		count_ = drawn_ = fills_ = 0;
		next_ = now + (++lines_ < 3 ? std::chrono::seconds(10) : std::chrono::seconds(60));
	}

private:
	std::mutex mutex_;
	double sum_[kStageCount] = {};
	int count_ = 0, drawn_ = 0, fills_ = 0, lines_ = 0;
	std::chrono::steady_clock::time_point next_;
};
FrameStats g_frame_stats;

} // namespace

bool render(FILTER_PROC_VIDEO* v) {
	auto* d = static_cast<EffectData*>(v->userdata);
	if (!d) return false;
	int w = 0, h = 0;
	if (!v->get_image_resource_size(L"object", &w, &h) || w <= 0 || h <= 0) return false;
	const Settings s = read_settings();
	std::lock_guard<std::mutex> lock(d->mutex);
	double stage_ms[kStageCount] = {};
	auto stage_start = std::chrono::steady_clock::now();
	auto stage_end = [&](FrameStage stage) {
		const auto now = std::chrono::steady_clock::now();
		stage_ms[stage] += std::chrono::duration<double, std::milli>(now - stage_start).count();
		stage_start = now;
	};

	// 1. 速度の表と、秒を t に直す関数（進行度モードでは「速度」欄の値で直す。決定事項）
	// 速度の表は速度モードだけで使う（進行度モードでは作らない。個別オブジェクトでパーツごとにトラックを読まないように）
	static const SpeedTable kNoTable;
	const SpeedTable& table = s.drive == ui::kDriveSpeed ? speed_table(v, d, s) : kNoTable;
	auto sec_to_t = [&](double sec) { return s.drive == ui::kDriveSpeed ? table.t_at_sec(sec) : sec * s.speed; };

	// 2. 入力のアルファ（と別レイヤー）→ キー → T
	// 読み戻し用のメモリは使い回す（毎フレーム作ると、0で埋める時間がかかる）
	static thread_local std::vector<PIXEL_RGBA> pixels;
	static thread_local std::vector<uint8_t> alpha8;
	pixels.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
	alpha8.resize(pixels.size());
	stage_end(kStagePlan);
	v->get_image_data(pixels.data());
	stage_end(kStageRead);
	for (size_t i = 0; i < pixels.size(); i++) alpha8[i] = pixels[i].a;
	Hasher hf(3);	// 始点に関係しない所（形・境界・橋・速度マップ）
	Hasher hs(2);	// 始点
	hf.add(w);
	hf.add(h);
	hf.add_bytes(alpha8.data(), alpha8.size());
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
	// 拡大する塗りがあるか（形の外の T を延ばすかどうか）
	double max_grow = 0.0;
	for (int k = 0; k < s.fill_count; k++)
		if (!s.fills[k].keep_shape) max_grow = std::max(max_grow, s.fills[k].grow);
	// 延ばす距離は段階にする（拡大を動かしても、毎フレーム作り直さないように）：16, 32, 64, … px
	double extend_px = 0.0;
	if (max_grow > 0.0) {
		extend_px = 16.0;
		while (extend_px < max_grow + 2.0) extend_px *= 2.0;
	}
	hf.add(extend_px);
	// 形の距離は、拡大縮小を使う塗りがあるときだけ作って送る
	bool need_geom = extend_px > 0.0;
	for (int k = 0; k < s.fill_count; k++)
		if (s.fills[k].grow < 0.0) need_geom = true;
	hf.add(need_geom);
	// 確認表示用の画像は、表示するときだけ作る
	const bool need_view = s.view == ui::kViewSpeedMap || s.view == ui::kViewBorders || s.composite == ui::kCompositeSpeedMap;
	hf.add(need_view);
	// 計算解像度（1/2・等倍・2倍）。T は出力の px に直すので、速度の意味は変わらない
	const double calc_scale = s.resolution == ui::kResHalf ? 0.5 : s.resolution == ui::kResDouble ? 2.0 : 1.0;
	hf.add(calc_scale);
	// 境界とブリッジ
	hf.add(s.border_expand);
	hf.add(s.bridge_auto);
	if (s.bridge_auto) hf.add(s.bridge_max_distance);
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
	const uint64_t field_key = hf.value();
	hs.add(field_key);
	const uint64_t key = hs.value();

	ArrivalCache& c = cache_slot(d, CacheId{ v->object->id, v->object->index });
	if (!c.valid || c.key != key || c.width != w || c.height != h) {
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
		for (int k = 0; k < s.point_count; k++) {
			const auto& p = s.points[k];
			in.points.push_back(Source{ p.x + w * 0.5, p.y + h * 0.5, p.radius, sec_to_t(p.delay) });
		}
		in.noise = s.noise;
		in.sec_to_t = sec_to_t;
		in.layer_value = std::move(layer_value);
		in.extend_px = extend_px;
		in.need_geom = need_geom;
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
			log::warn(L"[AutoFill2] 到達時間を計算できない（メモリ不足など）：%dx%d", w, h);
			c.valid = false;
			c.field_valid = false;
			return false;
		}
		c.packed = std::move(out.packed);
		c.visible = out.visible;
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
		log::info(L"[AutoFill2] 到達時間を計算%ls：%dx%d 始点=%ls%ls 形=%d 自動の橋=%d 線=%d 届いた=%d px Tの最大=%.1f 個別=%d %.1f ms",
				  reuse_field ? L"（始点から先だけ）" : L"", w, h, kind, out.moved ? L"（透明な点を近い所へ動かした）" : L"",
				  c.field.bridges.components, c.field.bridges.bridges,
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
		log::info(L"[AutoFill2]   内訳(ms):%ls / キャッシュ %zu 個 %.1f MB（全体 %.1f MB）", detail.c_str(), d->arrival.size(),
				  d->cache_bytes / 1048576.0, total / 1048576.0);
	}

	stage_end(kStageCalc);

	// 3. 今の t
	// 進行度100%の t：見えている所の T の最大に、先端が柔らかい分（網点の幅・縁のぼかし・ゆらぎ・アンチエイリアス）を足す。
	// 足さないと、100%になった瞬間に残りの網点などが一気に埋まる（実機の動画。個別オブジェクトのパーツごとにカクつく）
	const double soft_px = s.tip.width + s.edge_blur * 0.5 + s.wobble_amount + 0.5;
	const double t_full = static_cast<double>(c.visible.t_max) + soft_px;
	// 秒：速度モードと、進行度が動く進行度モードはオブジェクトの先頭からの秒。
	// 進行度が動かない進行度モードは「速度」欄の値で t を秒に直す（前からの決定事項）
	double t_now = 0.0, now_sec = 0.0;
	const double progress_speed = s.speed > 1e-6 ? s.speed : 1.0;
	std::function<double(double)> sec_of_t;
	std::function<double(double)> t_of_progress;  // 進行度が動くときだけ：秒 → その秒の進行度の t
	// オブジェクト毎の遅延：個別オブジェクトの順位（順番の設定。S9）× 遅延 だけ時間を遅らせて t を読む（Tは変わらない）
	const auto* obj = v->object;
	const double rank = obj->num > 1 ? char_rank(std::max(obj->index, 0), obj->num, static_cast<CharOrder>(s.char_order), s.char_seed) : 0.0;
	const double delay_sec = rank * s.char_delay;
	// 逆再生（S9）：オブジェクトの最後から読む（最後のフレームの絵が最初に出て、塗られた逆の順に消える）
	const double frame_now = s.reverse ? std::max(obj->frame_total - 1, 0) - obj->frame : obj->frame;
	// ループ（S10）：遅延を引いたあとの秒を、周期で繰り返す（往復は行って戻る）。始まる前（負）はそのまま
	auto looped = [&](double sec) { return loop_time(sec, s.loop, s.loop_period); };
	const bool remapped = s.reverse || s.loop != ui::kLoopNone;	 // オブジェクトのフレームと読む時刻が違う
	if (s.drive == ui::kDriveSpeed) {
		const double fps = std::max(table.fps(), 1e-6);
		now_sec = looped(frame_now / fps - delay_sec);
		t_now = table.t_at_frame(now_sec * fps);
		sec_of_t = [&](double t) { return table.sec_at_t(t); };
	} else if (const ProgressTimeline* tl = progress_timeline(v, d, s)) {
		// 進行度が動くとき：秒はオブジェクトの先頭からの秒。今の t も、塗りの開始・終了・繰り返しの帯も、
		// 「その秒の進行度」から作る（進行度のイージングが、塗り2〜5やオブジェクト毎の遅延にもそのまま遅れて付く）
		const double vmax = t_full;
		// 今の時刻：個別オブジェクトのパーツなどで時間がずれていると、オブジェクトのフレームの値と「今の進行度」が合わない。
		// そのときは表の中で今の進行度と同じ値になる、いちばん近い時刻を今とする（パーツごとに毎フレーム同じ答えになる）
		double base_sec = frame_now / fps_of(v);
		double matched = 0.0;
		if (!remapped && tl->sec_matching(s.progress, base_sec, matched)) base_sec = matched;
		now_sec = looped(base_sec - delay_sec);
		if (delay_sec <= 0.0 && !remapped) {
			// 遅延がなければ、今の t は「今の進行度」そのもの（表の誤差を入れない）
			t_now = s.progress >= 100.0 ? ProgressTimeline::kFull : std::clamp(s.progress, 0.0, 100.0) / 100.0 * vmax;
		} else {
			t_now = tl->t_at(now_sec, vmax);
		}
		t_of_progress = [tl, vmax](double sec) { return tl->t_at(sec, vmax); };
		sec_of_t = [tl, vmax](double t) { return tl->sec_reaching(t, vmax); };
	} else {
		// 進行度が動かないとき（キーフレームなし）や読めないとき：t を「速度」欄の値で秒に直す（前の動き）
		// オブジェクト毎の遅延：遅延の分だけ前のフレームで進行度を読む。読めなければ今の t から遅延の分を引く
		double progress = s.progress, shift_t = 0.0;
		if (delay_sec > 0.0 || remapped) {
			double p = 0.0;
			const double frame_read = looped(frame_now / fps_of(v) - delay_sec) * fps_of(v);
			if (track_at(v, d, kProgressItem, s.progress, frame_read, p)) {
				progress = frame_read < 0.0 ? 0.0 : p;
			} else {
				shift_t = delay_sec * progress_speed;
			}
		}
		t_now = std::clamp(progress, 0.0, 100.0) / 100.0 * t_full - shift_t;
		now_sec = t_now / progress_speed;
		if (progress >= 100.0 && shift_t == 0.0) t_now = 1e30;	// 100%では届く所を全部埋める（先端のぼかしも残さない）
		sec_of_t = [&](double t) { return t / progress_speed; };
	}

	// 帯を作るときの「秒 → t」。今の秒ちょうどは今の t（進行度100%で全部埋めるため）
	auto t_of_sec = [&](double sec) {
		if (sec >= now_sec - 1e-9) return t_now;
		if (s.drive == ui::kDriveSpeed) return table.t_at_sec(sec);
		return t_of_progress ? t_of_progress(sec) : sec * progress_speed;
	};

	// 描く塗りを決める。見えない塗り（始まっていない、上の塗りに全部隠れる）は描かない（src/core/fill_plan.h）
	// 順序の小さい方から（同じなら塗りの番号順）
	// t が0以下（1フレーム目、進行度0%、オブジェクト毎の遅延で始まる前）は何も塗らない。
	// 始点の半径の中は T = 0 なので、そのままだと1フレーム目に点が出てしまう
	const bool result_view = s.view == ui::kViewResult;
	std::vector<Band> bands[ui::kMaxFills];
	FillPlan plan;
	if (t_now > 0.0) {
		std::vector<int> order;
		for (int k = 0; k < s.fill_count; k++) order.push_back(k);
		std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return s.fills[a].order < s.fills[b].order; });
		std::vector<PlanFill> fills;
		for (int k : order) {
			const auto& f = s.fills[k];
			bands[k] = make_bands(now_sec, f.start, f.end, f.repeat, f.duration, t_of_sec);
			PlanFill p;
			p.index = k;
			p.blend = static_cast<Blend>(f.blend);
			p.opacity = static_cast<float>(f.opacity);
			p.original = f.mode == ui::kFillOriginal;
			p.opaque = p.original || (f.mode == ui::kFillColor && f.color.a == 255) ||
					   (f.mode == ui::kFillGradient &&
						std::all_of(f.gradient.begin(), f.gradient.end(), [](const GradientStop& g) { return g.a >= 1.0f; }));
			p.started = std::any_of(bands[k].begin(), bands[k].end(), [](const Band& b) { return b.t_start > -1e29f; });
			// 先端から1になるまでの px。網点の先端では、縁のぼかしは使わない（render_ps.hlsl の band_cover）
			p.full = bands_full(bands[k], c.visible, (s.tip.width > 0.0f ? s.tip.width : std::max(s.edge_blur * 0.5, 0.5)) + s.wobble_amount);
			p.grow = f.grow;
			p.blur = f.blur;
			p.displace = f.displace;
			p.keep_shape = f.keep_shape;
			fills.push_back(p);
		}
		plan = plan_fills(fills, c.visible.all_reached);
	}
	// 先端の縁取り（S10）：先端がまだ形の中にあるときだけ
	const std::vector<Band> line_band{ Band{ static_cast<float>(t_now), -1e30f } };
	const bool draw_line = t_now > 0.0 && s.line_width > 0.0 && s.line_opacity > 0.0 &&
						   !bands_full(line_band, c.visible, s.line_width + std::max(s.edge_blur * 0.5, 0.5) + s.wobble_amount);
	// 元画像の塗りが全部を覆っていて、ほかに足す物が無ければ、元画像のまま（GPU で何もしない）
	if (result_view && plan.source_only && !draw_line && max_grow <= 0.0 && s.output == ui::kOutputResult &&
		s.composite == ui::kCompositeNone && !s.preview_input) {
		stage_end(kStagePlan);
		g_frame_stats.add(stage_ms, 0, s.fill_count);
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
			build_sec_table(sec_of_t, c.packed.scale, kTableN, sec_table);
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

	// 4. GPU：塗りごとに描く → ぼかし → 合成。最後に下地の上に置く
	const LPCWSTR kSrc = L"resource:af2_src";
	const LPCWSTR kArrival = L"resource:af2_arrival";
	const LPCWSTR kTable = L"resource:af2_table";
	const LPCWSTR kGeom = L"resource:af2_geom";
	const LPCWSTR kFillLayer = L"resource:af2_fill_layer";
	const LPCWSTR kNone = L"resource:af2_none";	 // 使わない所に渡す1×1の透明
	const LPCWSTR kWork[4] = { L"resource:af2_work0", L"resource:af2_work1", L"resource:af2_work2", L"resource:af2_work3" };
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
		log::warn(L"[AutoFill2] 描画：元画像のコピーに失敗");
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
	} else if (s.view == ui::kViewResult && s.composite == ui::kCompositeSpeedMap) {
		// 速度マップに重ねるときは A に速度マップを入れる（A は始点の表示にしか使わないため）
		swapped = c.packed.data;
		const uint16_t one = float_to_half(1.0f);
		for (size_t i = 0; i < n_px; i++) swapped[i * 4 + 3] = c.field.map_half.empty() ? one : c.field.map_half[i];
	}
	// T と形は、同じ物なら GPU に置いた物を使う（gpu_cache.h）
	auto upload_cached = [&](LPCWSTR name, const std::vector<uint16_t>& data, gpu::CachedTexture& cache) {
		if (!gpu::send_cached(v, name, data, w, h, cache)) return false;
		made.push_back(name);
		return true;
	};
	// 何も塗らないとき（始まる前、オブジェクト毎の遅延で待っている物）は、T も形も読まない
	const bool need_arrival = !result_view || !plan.draw.empty() || draw_line || s.composite == ui::kCompositeSpeedMap;
	const bool has_geom = need_arrival && c.geom_half.size() == n_px * 4;
	const LPCWSTR arrival_res = need_arrival ? kArrival : kNone;
	const LPCWSTR table_res = table_data.empty() ? kNone : kTable;
	const LPCWSTR geom_res = has_geom ? kGeom : kNone;
	stage_end(kStagePlan);
	if (!upload(kNone, kClear, 1, 1) ||
		(need_arrival && !(swapped.empty() ? upload_cached(kArrival, c.packed.data, c.packed_gpu) : upload(kArrival, swapped.data(), w, h))) ||
		(!table_data.empty() && !upload(kTable, table_data.data(), kTableN, kTableRows)) ||
		(has_geom && !upload_cached(kGeom, c.geom_half, c.geom_gpu))) {
		log::warn(L"[AutoFill2] 描画：T・表・形の送信に失敗");
		release_all();
		return false;
	}

	stage_end(kStageSend);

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
		float bands[kMaxBands][4];
	};
	static_assert(sizeof(RenderParams) == 144 + kMaxBands * 16, "constant buffer size");
	auto render_params = [&](int k, int view) {
		const auto& f = s.fills[k];
		RenderParams rp{};
		rp.t_now = static_cast<float>(t_now);
		rp.t_scale = c.packed.scale;
		rp.t_vis_max = c.visible.t_max;
		rp.view = view;
		rp.antialias = s.antialias ? 1 : 0;
		rp.fill_mode = f.mode;
		rp.mapping = f.mapping;
		rp.band_count = static_cast<int>(bands[k].size());
		for (size_t i = 0; i < bands[k].size(); i++) {
			rp.bands[i][0] = bands[k][i].t_start;
			rp.bands[i][1] = bands[k][i].t_end;
		}
		rp.color[0] = f.color.r / 255.0f;
		rp.color[1] = f.color.g / 255.0f;
		rp.color[2] = f.color.b / 255.0f;
		rp.color[3] = f.color.a / 255.0f;
		rp.now_sec = static_cast<float>(now_sec);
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
		rp.wob_time = static_cast<float>(now_sec * s.wobble_speed);
		rp.wob_seed = s.wobble_seed;
		rp.tile = f.tile ? 1 : 0;
		rp.tip_pattern = static_cast<int>(s.tip.pattern);
		rp.tip_width = s.tip.width;
		rp.tip_size = s.tip.size;
		rp.tip_cos = std::cos(s.tip.angle_deg * 3.14159265f / 180.0f);
		rp.tip_sin = std::sin(s.tip.angle_deg * 3.14159265f / 180.0f);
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
			if (fill_layer_made) log::info(L"[AutoFill2] 塗り%dのレイヤー%d（\"%ls\"）を読んだ", k + 1, f.layer, name);
			else log::warn(L"[AutoFill2] 塗り%dのレイヤー%d（\"%ls\"）を読めない", k + 1, f.layer, name);
		}
		return fill_layer_made ? kFillLayer : kNone;
	};
	auto run = [&](const BYTE* code, int size, LPCWSTR target, LPCWSTR* res, int n, void* params, int params_size, const wchar_t* what) {
		const bool ok = v->exec_pixelshader_data(code, size, target, res, n, params, params_size, nullptr, nullptr);
		if (!ok) log::warn(L"[AutoFill2] 描画：シェーダーの実行に失敗（%ls）", what);
		return ok;
	};
	auto render_fill = [&](RenderParams& rp, LPCWSTR layer, LPCWSTR target, const wchar_t* what) {
		LPCWSTR res[] = { kSrc, arrival_res, table_res, geom_res, layer };
		return run(g_render_ps, static_cast<int>(sizeof(g_render_ps)), target, res, 5, &rp, static_cast<int>(sizeof(rp)), what);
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
	constexpr int kBlurWork = 3;
	bool work_made[4] = {};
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
	auto free_work = [&](int other) {	 // acc でも other でもない物
		for (int i = 0;; i++)
			if (i != acc && i != other) return i;
	};
	// 作業用の画像 layer を今までの重ねに足す
	auto add_layer = [&](int layer, int mode, double opacity, const wchar_t* what) {
		if (acc < 0 && opacity >= 1.0) {
			acc = layer;	 // 下が何も無く、不透明度100%なら、合成の結果は同じ絵（plan が下の無いシルエット・ステンシルを外している）
			return true;
		}
		const int target = free_work(layer);
		CompositeParams cp{ mode, static_cast<float>(opacity), acc < 0 ? 1 : 0, 0 };
		LPCWSTR res[] = { acc < 0 ? kNone : kWork[acc], kWork[layer] };
		const bool done = run(g_composite_ps, static_cast<int>(sizeof(g_composite_ps)), work(target), res, 2, &cp, static_cast<int>(sizeof(cp)), what);
		acc = target;
		return done;
	};
	bool ok = true;
	for (int k : plan.draw) {
		const auto& f = s.fills[k];
		const int layer = free_work(-1);
		RenderParams rp = render_params(k, 0);
		ok = render_fill(rp, fill_layer_of(k), work(layer), L"塗り") && (f.blur <= 0.0 || blur_image(kWork[layer], f.blur, f.keep_shape, L"ぼかし")) &&
			 add_layer(layer, f.blend, f.opacity, L"合成");
		if (!ok) break;
	}
	if (ok && draw_line) {
		// 今の先端に幅 px の線（単色、帯は今の t だけ）。形の外には出さない。光はぼかして加算で重ねる
		RenderParams rp = render_params(0, 0);
		rp.fill_mode = ui::kFillColor;
		rp.color[0] = s.line_color.r / 255.0f;
		rp.color[1] = s.line_color.g / 255.0f;
		rp.color[2] = s.line_color.b / 255.0f;
		rp.color[3] = s.line_color.a / 255.0f;
		rp.band_count = 1;
		rp.bands[0][0] = line_band[0].t_start;
		rp.bands[0][1] = line_band[0].t_end;
		rp.grow = 0.0f;
		rp.displace = 0.0f;
		rp.keep_shape = 1;
		rp.tip_width = 0.0f;
		rp.line_width = static_cast<float>(s.line_width);
		const int layer = free_work(-1);
		ok = render_fill(rp, kNone, work(layer), L"縁取り") && add_layer(layer, ui::kBlendNormal, s.line_opacity, L"縁取り");
		if (ok && s.line_glow > 0.0) {
			// 線の絵が今の重ねそのもの（塗りが無い）なら、ぼかすと線まで消えるので描き直す
			const int glow = acc == layer ? free_work(-1) : layer;
			if (glow != layer) ok = render_fill(rp, kNone, work(glow), L"縁取り");
			ok = ok && blur_image(kWork[glow], s.line_glow, false, L"縁取りの光") && add_layer(glow, ui::kBlendAdd, s.line_opacity, L"縁取りの光");
		}
	}
	if (fill_layer_made) v->release_image_resource(kFillLayer);
	struct FinalParams {
		int composite, has_fill, preview;
		float max_grow;
		int output, unused[3];
	} fp{ s.composite, ok && acc >= 0 ? 1 : 0, s.preview_input ? 1 : 0, static_cast<float>(max_grow), s.output, { 0, 0, 0 } };
	static_assert(sizeof(FinalParams) == 32, "constant buffer size");
	LPCWSTR r3[] = { acc < 0 ? kNone : kWork[acc], kSrc, arrival_res, geom_res };  // 塗りが無ければ t0 は読まない
	const bool ok2 = run(g_final_ps, static_cast<int>(sizeof(g_final_ps)), L"object", r3, 4, &fp, static_cast<int>(sizeof(fp)), L"仕上げ");
	release_all();
	stage_end(kStageDraw);
	g_frame_stats.add(stage_ms, static_cast<int>(plan.draw.size()), s.fill_count);
	return ok && ok2;
}

} // namespace af2::engine
