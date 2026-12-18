// 1フレームの塗り（docs/01_構成案.md 2章）
//   1. 速度の積み上げ表（中間点つきの速度を台形で足す）
//   2. 入力のアルファから F を作り、T を計算する（キャッシュがあれば使う）
//   3. 今の t（速度モード：表から、進行度モード：見えている所の T の最大 × 進行度）
//   4. GPU：T を16bit×2に分けて送り、塗る
#include "engine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

#include "core/arrival.h"
#include "core/bridge.h"
#include "core/fmm.h"
#include "core/half.h"
#include "core/hash.h"
#include "core/image.h"
#include "core/seeds.h"
#include "core/speed_map.h"
#include "core/speed_table.h"
#include "effect_data.h"
#include "items.h"
#include "log.h"
#include "shaders/render_ps.h"

namespace af2::engine {

namespace {

constexpr LPCWSTR kSpeedItem = L"速度";	// 速度の設定名（エイリアスファイルのキーの名称と同じと見なす）
constexpr size_t kMaxCachePerEffect = 256;	// 個別オブジェクトの文字数の上限の目安。超えたら古い物から捨てる

// フィルタ処理中に値が書き換わらないよう、最初に写しておく
struct PointSetting {
	double x = 0.0, y = 0.0, radius = 0.0, delay = 0.0;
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
	double border = 1.0;  // 0〜1
	// 速度マップ
	double map_influence = 100.0;
	bool map_border = false, map_flow = true, map_turbulence = false;
	BorderSlowParams border_slow;
	FlowParams flow;
	TurbulenceParams turbulence;
	int map_layer = 0;
	int map_channel = ui::kChannelLuma;
	// 境界とブリッジ
	double border_expand = 0.0;
	bool bridge_auto = true;
	double bridge_max_distance = 0.0;  // 0 = 無制限
	bool bridge_lines = false;
	int bridge_layer = 0;
	int bridge_channel = ui::kChannelAlpha;
	double bridge_thickness = 3.0;
	int line_count = 0;
	ui::BridgeLines::Line lines[ui::BridgeLines::kMaxLines] = {};
	double exposure = 1.0;
	int view = ui::kViewResult;
	bool antialias = true;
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
	s.border_expand = ui.border_expand->value;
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
	s.view = ui.view->value;
	s.antialias = ui.antialias->value;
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
int detect_frame_base(FILTER_PROC_VIDEO* v, EffectData* d, double speed_now) {
	EDIT_SECTION* e = v->edit;
	const auto* o = v->object;
	if (!e || !e->get_effect_track_value || !o->effect_handle) return d->frame_base;
	double v0 = 0.0, v1 = 0.0;
	const bool ok0 = e->get_effect_track_value(o->effect_handle, kSpeedItem, o->frame, &v0);
	const bool ok1 = e->get_effect_track_value(o->effect_handle, kSpeedItem, o->frame_s + o->frame, &v1);
	const bool m0 = ok0 && same_value(v0, speed_now);
	const bool m1 = ok1 && same_value(v1, speed_now);
	int base = d->frame_base;
	if (m0 && !m1) base = 0;
	if (m1 && !m0) base = 1;
	if (base != d->frame_base) {
		d->frame_base = base;
		log::info(L"[AutoFill2] 速度を読むフレーム番号：%ls（今のフレーム=%d、開始フレーム=%d、オブジェクト基準で%.3f、シーン基準で%.3f、今の値%.3f）",
				  base == 0 ? L"オブジェクト基準" : L"シーン基準", o->frame, o->frame_s, v0, v1, speed_now);
	}
	if (!m0 && !m1) return -2;	// どちらも合わない（読めない）
	return base;
}

// 速度の積み上げ表。速度の設定文字列・区間・fps・長さ・露出が同じなら作り直さない
const SpeedTable& speed_table(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s) {
	const auto* o = v->object;
	const double fps = fps_of(v);
	const int frames = std::max(o->frame_total, 1);
	EDIT_SECTION* e = v->edit;
	const int base = detect_frame_base(v, d, s.speed);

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

ArrivalCache& cache_slot(EffectData* d, int index) {
	auto& c = d->arrival[index];
	c.last_used = ++d->use_counter;
	if (d->arrival.size() > kMaxCachePerEffect) {
		auto oldest = d->arrival.end();
		for (auto it = d->arrival.begin(); it != d->arrival.end(); ++it) {
			if (it->first == index) continue;
			if (oldest == d->arrival.end() || it->second.last_used < oldest->second.last_used) oldest = it;
		}
		if (oldest != d->arrival.end()) d->arrival.erase(oldest);
	}
	return d->arrival[index];
}


// 半径の中を始点の強さ1にする（確認表示用）
void mark_disk(ImageF& img, double cx, double cy, double r) {
	const int x0 = std::max(0, static_cast<int>(std::floor(cx - r))), x1 = std::min(img.width - 1, static_cast<int>(std::ceil(cx + r)));
	const int y0 = std::max(0, static_cast<int>(std::floor(cy - r))), y1 = std::min(img.height - 1, static_cast<int>(std::ceil(cy + r)));
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++)
			if (std::hypot(x + 0.5 - cx, y + 0.5 - cy) <= r) img.at(x, y) = 1.0f;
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
		const float a = p.a / 255.0f;
		value.pixels[i] = channel == ui::kChannelAlpha ? a : (0.299f * p.r + 0.587f * p.g + 0.114f * p.b) / 255.0f * a;
	}
	hash = hash_bytes(px.data(), px.size() * sizeof(PIXEL_RGBA), static_cast<uint64_t>(channel));
	return true;
}

} // namespace

bool render(FILTER_PROC_VIDEO* v) {
	auto* d = static_cast<EffectData*>(v->userdata);
	if (!d) return false;
	int w = 0, h = 0;
	if (!v->get_image_resource_size(L"object", &w, &h) || w <= 0 || h <= 0) return false;
	const Settings s = read_settings();
	std::lock_guard<std::mutex> lock(d->mutex);

	// 1. 速度の表と、秒を t に直す関数（進行度モードでは「速度」欄の値で直す。決定事項）
	const SpeedTable& table = speed_table(v, d, s);
	auto sec_to_t = [&](double sec) { return s.drive == ui::kDriveSpeed ? table.t_at_sec(sec) : sec * s.speed; };

	// 2. 入力のアルファ（と別レイヤー）→ キー → T
	std::vector<PIXEL_RGBA> pixels(static_cast<size_t>(w) * static_cast<size_t>(h));
	v->get_image_data(pixels.data());
	std::vector<uint8_t> alpha8(pixels.size());
	for (size_t i = 0; i < pixels.size(); i++) alpha8[i] = pixels[i].a;
	Hasher hs(2);
	hs.add(w);
	hs.add(h);
	hs.add_bytes(alpha8.data(), alpha8.size());
	hs.add(s.border);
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
		hs.add_bytes(d->speed.key.data(), d->speed.key.size());	 // 秒 → t の表
	} else {
		hs.add(s.layer);
		hs.add(s.layer_channel);
		uint64_t layer_hash = 0;
		const bool ok = s.layer > 0 && read_layer(v, d, kLayerSource, s.layer, s.layer_channel, layer_value, layer_hash);
		hs.add(ok);
		hs.add(layer_hash);
	}
	// 速度マップ
	hs.add(s.map_influence);
	hs.add(s.map_border);
	hs.add(s.map_flow);
	hs.add(s.map_turbulence);
	if (s.map_border) {
		hs.add(s.border_slow.blur);
		hs.add(s.border_slow.erode);
	}
	if (s.map_flow) {
		const auto& f = s.flow;
		hs.add(f.outline);
		hs.add(f.threshold);
		hs.add(f.smoothness);
		hs.add(f.lines);
		hs.add(f.line_width);
		hs.add(f.inset);
		hs.add(f.softness);
		hs.add(f.invert);
		if (f.outline == Outline::Edges) hs.add_bytes(pixels.data(), pixels.size() * sizeof(PIXEL_RGBA));	// 輝度も使う
	}
	if (s.map_turbulence) {
		const auto& t = s.turbulence;
		hs.add(t.complexity);
		hs.add(t.evolution);
		hs.add(t.scale);
		hs.add(t.brightness);
		hs.add(t.contrast);
		hs.add(t.seed);
	}
	// 境界とブリッジ
	hs.add(s.border_expand);
	hs.add(s.bridge_auto);
	if (s.bridge_auto) hs.add(s.bridge_max_distance);
	hs.add(s.bridge_thickness);
	hs.add(s.bridge_lines);
	if (s.bridge_lines) {
		hs.add(s.line_count);
		for (int i = 0; i < s.line_count; i++) {
			hs.add(s.lines[i].x0);
			hs.add(s.lines[i].y0);
			hs.add(s.lines[i].x1);
			hs.add(s.lines[i].y1);
		}
	}
	ImageF bridge_layer_value;
	hs.add(s.bridge_layer);
	if (s.bridge_layer > 0) {
		uint64_t h2 = 0;
		const bool ok = read_layer(v, d, kLayerBridge, s.bridge_layer, s.bridge_channel, bridge_layer_value, h2);
		hs.add(ok);
		hs.add(h2);
		hs.add(s.bridge_channel);
	}
	ImageF map_layer_value;
	hs.add(s.map_layer);
	if (s.map_layer > 0) {
		uint64_t h2 = 0;
		const bool ok = read_layer(v, d, kLayerSpeedMap, s.map_layer, s.map_channel, map_layer_value, h2);
		hs.add(ok);
		hs.add(h2);
		hs.add(s.map_channel);
	}
	const uint64_t key = hs.value();

	ArrivalCache& c = cache_slot(d, v->object->index);
	if (!c.valid || c.key != key || c.width != w || c.height != h) {
		const auto start = std::chrono::steady_clock::now();
		ImageF alpha(w, h), speed, t, initial, strength;
		for (size_t i = 0; i < alpha8.size(); i++) alpha.pixels[i] = alpha8[i] / 255.0f;
		// 境界の拡張 → 橋（自動・線・レイヤー）。橋は A に足すだけで、見た目には出ない
		ImageF shape = alpha;
		expand_border(shape, s.border_expand);
		ImageF bridge(w, h, 0.0f);
		AutoBridgeStats bs{};
		if (s.bridge_auto) {
			std::vector<Segment> segs;
			bs = auto_bridges(shape, s.bridge_max_distance, segs);
			draw_segments(segs, s.bridge_thickness, bridge);
		}
		if (s.bridge_lines && s.line_count > 0) {
			std::vector<Segment> segs;
			for (int i = 0; i < s.line_count; i++) {
				const auto& l = s.lines[i];
				segs.push_back(Segment{ l.x0 + w * 0.5, l.y0 + h * 0.5, l.x1 + w * 0.5, l.y1 + h * 0.5 });
			}
			draw_segments(segs, s.bridge_thickness, bridge);
		}
		if (!bridge_layer_value.empty()) {
			ImageF placed;
			place_centered(w, h, bridge_layer_value, placed);
			add_bridge(bridge, placed);
		}
		ImageF reach = shape;  // 塗りが通れる所
		add_bridge(reach, bridge);
		speed_from_alpha(reach, s.border, speed);
		c.shape_half.resize(shape.pixels.size());
		c.bridge_half.resize(bridge.pixels.size());
		for (size_t i = 0; i < shape.pixels.size(); i++) {
			c.shape_half[i] = float_to_half(std::clamp(shape.pixels[i], 0.0f, 1.0f));
			c.bridge_half[i] = float_to_half(std::clamp(bridge.pixels[i], 0.0f, 1.0f));
		}
		// 速度マップ：オンにした種類を掛け合わせて F に掛ける
		ImageF m, map;
		if (s.map_border) {
			border_slow_map(shape, s.border_slow, map);
			multiply_into(m, map);
		}
		if (s.map_flow) {
			ImageF luma(w, h);
			for (size_t i = 0; i < pixels.size(); i++) {
				const auto& p = pixels[i];
				luma.pixels[i] = (0.299f * p.r + 0.587f * p.g + 0.114f * p.b) / 255.0f * (p.a / 255.0f);
			}
			flow_map(shape, luma, s.flow, map);
			multiply_into(m, map);
		}
		if (s.map_turbulence) {
			turbulence_map(w, h, s.turbulence, map);
			multiply_into(m, map);
		}
		if (!map_layer_value.empty()) {
			layer_map(w, h, map_layer_value, map);
			multiply_into(m, map);
		}
		apply_speed_map(speed, m, s.map_influence);
		c.map_half.clear();
		if (!m.empty()) {
			c.map_half.resize(m.pixels.size());
			for (size_t i = 0; i < m.pixels.size(); i++) c.map_half[i] = float_to_half(std::clamp(m.pixels[i], 0.0f, 1.0f));
		}
		std::vector<Source> sources;
		int moved = 0;
		if (s.source == ui::kSourcePoints) {
			strength = ImageF(w, h, 0.0f);
			for (int k = 0; k < s.point_count; k++) {
				const auto& p = s.points[k];
				Source src{ p.x + w * 0.5, p.y + h * 0.5, p.radius, sec_to_t(p.delay) };
				if (snap_to_opaque(reach, src.x, src.y)) moved++;
				sources.push_back(src);
				mark_disk(strength, src.x, src.y, std::max(p.radius, 1.0));
			}
		} else if (s.source == ui::kSourceNoise) {
			noise_seeds(w, h, s.noise, sec_to_t, initial, strength);
		} else if (!layer_value.empty()) {
			layer_seeds(w, h, layer_value, initial, strength);
		}
		const FmmStats st = fast_marching(speed, sources, t, initial.empty() ? nullptr : &initial);
		pack_arrival(t, speed, c.packed, &strength);
		c.visible_t_max = visible_t_max(alpha, t);
		c.key = key;
		c.width = w;
		c.height = h;
		c.valid = true;
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		const wchar_t* kind = s.source == ui::kSourcePoints ? L"点" : s.source == ui::kSourceNoise ? L"ノイズ" : L"レイヤー";
		log::info(L"[AutoFill2] 到達時間を計算：%dx%d 始点=%ls%ls 形=%d 自動の橋=%d 線=%d 届いた=%d px Tの最大=%.1f 個別=%d %.1f ms", w, h,
				  kind, moved ? L"（透明な点を近い所へ動かした）" : L"", bs.components, bs.bridges, s.bridge_lines ? s.line_count : 0, st.known,
				  st.t_max, v->object->index, ms);
	}

	// 3. 今の t
	double t_now = 0.0;
	if (s.drive == ui::kDriveSpeed) {
		t_now = table.t_at_frame(v->object->frame);
	} else {
		t_now = std::clamp(s.progress, 0.0, 100.0) / 100.0 * c.visible_t_max;
		if (s.progress >= 100.0) t_now = 1e30;	// 100%では届く所を全部埋める（先端のぼかしも残さない）
	}

	// 4. GPU
	const LPCWSTR kSrc = L"resource:af2_src";
	const LPCWSTR kArrival = L"resource:af2_arrival";
	if (!v->copy_image_resource(kSrc, L"object")) {
		log::warn(L"[AutoFill2] 描画：元画像のコピーに失敗");
		return false;
	}
	// 速度マップの表示では B（F）を速度マップに入れ替えて送る（マップが無いときは1＝白）
	const uint16_t* upload = c.packed.data.data();
	std::vector<uint16_t> map_upload;
	if (s.view == ui::kViewSpeedMap) {
		map_upload = c.packed.data;
		const uint16_t one = float_to_half(1.0f);
		for (size_t i = 0; i < static_cast<size_t>(w) * h; i++) map_upload[i * 4 + 2] = c.map_half.empty() ? one : c.map_half[i];
		upload = map_upload.data();
	} else if (s.view == ui::kViewBorders && c.shape_half.size() == static_cast<size_t>(w) * h) {
		// 境界とブリッジの表示では R = 形、G = 橋 を送る
		map_upload = c.packed.data;
		for (size_t i = 0; i < static_cast<size_t>(w) * h; i++) {
			map_upload[i * 4 + 0] = c.shape_half[i];
			map_upload[i * 4 + 1] = c.bridge_half[i];
		}
		upload = map_upload.data();
	}
	if (!v->set_image_resource_data(kArrival, upload, w, h, w * 8, INPUT_PIXEL_FORMAT::HF64)) {
		log::warn(L"[AutoFill2] 描画：Tの送信に失敗");
		v->release_image_resource(kSrc);
		return false;
	}
	struct Params {
		float t_now, t_scale, t_vis_max;
		int view, antialias, unused[3];
	} params = { static_cast<float>(t_now), c.packed.scale, c.visible_t_max, s.view == ui::kViewArrival ? 1 : s.view == ui::kViewSeeds ? 2 : s.view == ui::kViewSpeedMap ? 3 : s.view == ui::kViewBorders ? 4 : 0, s.antialias ? 1 : 0,
				 { 0, 0, 0 } };
	static_assert(sizeof(Params) % 16 == 0, "constant buffer size");
	LPCWSTR resources[] = { kSrc, kArrival };
	const bool ok = v->exec_pixelshader_data(g_render_ps, static_cast<int>(sizeof(g_render_ps)), L"object", resources, 2, &params,
											 static_cast<int>(sizeof(params)), nullptr, nullptr);
	if (!ok) log::warn(L"[AutoFill2] 描画：シェーダーの実行に失敗");
	v->release_image_resource(kSrc);
	v->release_image_resource(kArrival);
	return ok;
}

} // namespace af2::engine
