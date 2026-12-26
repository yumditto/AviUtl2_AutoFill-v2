#include "clock.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

#include "core/char_order.h"
#include "core/ease.h"
#include "core/hash.h"
#include "core/loop_time.h"
#include "layers.h"
#include "log.h"

namespace af2 {

namespace {

constexpr LPCWSTR kSpeedItem = L"速度";	// 速度の設定名（エイリアスファイルのキーの名称と同じと見なす）
constexpr LPCWSTR kProgressItem = L"進行度";	// オブジェクト毎の遅延で、前のフレームの進行度を読む

// オブジェクトの区間（中間点の位置）。トラックの表を作り直すかどうかを決めるのに使う
std::string sections_key(FILTER_PROC_VIDEO* v) {
	const EDIT_SECTION* e = v->edit;
	const OBJECT_HANDLE object = v->object->handle;
	if (!e || !e->get_object_section_num || !object) return {};
	const int n = e->get_object_section_num(object);
	std::string key = "|sections=" + std::to_string(n);
	for (int i = 0; i < n && e->get_object_section_frame; i++) key += "," + std::to_string(e->get_object_section_frame(object, i));
	return key;
}

} // namespace

double fps_of(const FILTER_PROC_VIDEO* v) {
	const auto* sc = v->scene;
	if (sc && sc->rate > 0 && sc->scale > 0) return static_cast<double>(sc->rate) / sc->scale;
	return 30.0;
}

namespace {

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

} // namespace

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
	key += sections_key(v);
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

namespace {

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
	key += sections_key(v);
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

// イージングの表。設定が同じなら作り直さない
const ProgressTimeline& cached_ease(EaseCache& c, int mode, double power, double duration) {
	if (c.mode != mode || c.power != power || c.duration != duration) {
		c.mode = mode;
		c.power = power;
		c.duration = duration;
		c.timeline.build(ease_progress(static_cast<Ease>(mode), power), kEaseSamples / duration);
	}
	return c.timeline;
}

// 進め方「時間」の表（S12）
const ProgressTimeline& ease_timeline(EffectData* d, const Settings& s) { return cached_ease(d->ease, s.ease_mode, s.ease_power, s.ease_duration); }

// 巻き戻す退場（S16）。どの物の時計も、戻り始める時刻から先は「最後の状態」から0秒まで戻す
struct Rewind {
	bool on = false;
	double hold = 0.0;	// 戻り始める秒
	double keep = 1.0;	// 残っている割合（1 → 0）
	double after = 0.0; // 最後の塗りが、最初の塗りより遅れる秒
	double wait = 0.0;	// オブジェクト毎の遅延の最大
};
Rewind make_rewind(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s, double sec, double clip) {
	Rewind r;
	if (s.exit.kind != ui::kExitRewind || !(clip > 0.0)) return r;
	const double length = std::min(s.exit.length, clip);
	r.hold = clip - length;
	if (sec <= r.hold) return r;
	r.on = true;
	r.keep = 1.0 - std::clamp(exit_timeline(d, s).progress_at((sec - r.hold) / length) / 100.0, 0.0, 1.0);
	if (sec >= clip) r.keep = 0.0;
	for (int k = 0; k < s.fill_count; k++) {
		const auto& f = s.fills[k];
		if (f.on) r.after = std::max(r.after, (std::max(f.start, f.end) / 100.0 + f.repeat - 1) * f.duration);
	}
	r.wait = char_rank_last(v->object->num, static_cast<CharOrder>(s.char_order)) * s.char_delay;
	return r;
}

} // namespace

const ProgressTimeline& exit_timeline(EffectData* d, const Settings& s) { return cached_ease(d->exit_ease, s.exit.ease_mode, s.exit.ease_power, 1.0); }

FrameClock make_clock(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s, const SpeedTable& table) {
	FrameClock c;
	const auto* obj = v->object;
	// 逆再生（S9）：オブジェクトの最後から読む（最後のフレームの絵が最初に出て、塗られた逆の順に消える）
	const double frame = s.reverse ? std::max(obj->frame_total - 1, 0) - obj->frame : obj->frame;
	c.frame_sec = frame / fps_of(v);
	c.clip_sec = std::max(obj->frame_total - 1, 0) / fps_of(v);
	const Rewind back = make_rewind(v, d, s, c.frame_sec, c.clip_sec);
	// ループ（S10）：遅延を引いたあとの秒を、周期で繰り返す（往復は行って戻る）。始まる前（負）はそのまま
	auto looped = [&s](double sec) { return loop_time(sec, s.loop, s.loop_period); };
	// 巻き戻している間の秒。done：全部塗り終わる秒（止まっている時間は戻さない）
	auto rewound = [=, &s](double delay, double done, double spread) {
		if (s.loop != ui::kLoopNone) {	// ループは、戻り始めた時の位置から0へ
			const double sec = looped(back.hold - delay);
			return sec > 0.0 ? sec * back.keep : sec;
		}
		return std::min(back.hold, done + back.after + back.wait + spread) * back.keep - delay;
	};
	const bool remapped = s.reverse || s.loop != ui::kLoopNone;	 // オブジェクトのフレームと読む時刻が違う
	if (s.drive == ui::kDriveSpeed) {
		const double fps = std::max(table.fps(), 1e-6);
		c.now = [=, &table](double delay, double full, double spread) {
			Now n;
			n.sec = back.on ? rewound(delay, table.sec_at_t(full), spread) : looped(frame / fps - delay);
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
		double base = c.frame_sec, matched = 0.0;
		const bool own = s.drive == ui::kDriveProgress && !remapped && !back.on;
		if (own && tl->sec_matching(s.progress, base, matched)) base = matched;
		const double progress = s.progress;
		c.now = [=](double delay, double full, double spread) {
			Now n;
			n.sec = back.on ? rewound(delay, tl->sec_reaching(full, full), spread) : looped(base - delay);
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
	c.now = [=, &s](double delay, double full, double) {
		double progress = s.progress, shift = 0.0;
		if (delay > 0.0 || remapped) {
			double p = 0.0;
			const double at = looped(frame / fps - delay) * fps;
			if (track_at(v, d, kProgressItem, s.progress, at, p)) progress = at < 0.0 ? 0.0 : p;
			else shift = delay * rate;
		}
		Now n;
		n.t = std::clamp(progress, 0.0, 100.0) / 100.0 * full - shift;
		if (back.on) n.t *= n.t > 0.0 ? back.keep : 1.0;
		n.sec = n.t / rate;
		if (progress >= 100.0 && shift == 0.0 && !back.on) n.t = ProgressTimeline::kFull;  // 100%では届く所を全部埋める（先端のぼかしも残さない）
		return n;
	};
	c.t_at = [rate](double sec, double) { return sec * rate; };
	c.sec_at = [rate](double t, double) { return t / rate; };
	return c;
}

namespace {

// 移動（中間点）のあるトラックなら、オブジェクトの各フレームの値を返す。動かないときと、読めないときは nullptr
const std::vector<double>* moving_track(FILTER_PROC_VIDEO* v, EffectData* d, const FILTER_ITEM_TRACK* item, const std::string& sections) {
	const auto* o = v->object;
	EDIT_SECTION* e = v->edit;
	if (!e || !e->get_effect_track_value || !e->get_effect_item_value || !o->effect_handle) return nullptr;
	// 移動があるトラックの値の文字列には , が入る（docs/05 #25）
	const char* text = e->get_effect_item_value(o->effect_handle, item->name);
	if (!text || !std::strchr(text, ',')) return nullptr;
	std::string key = text;
	int base = detect_frame_base(v, d, item->name, item->value);
	if (base == -2) base = d->frame_base;
	const int offset = base == 1 ? o->frame_s : 0, frames = std::max(o->frame_total, 1);
	key += sections + "|frames=" + std::to_string(frames) + "|offset=" + std::to_string(offset);
	TrackSeries& c = d->tracks[item];
	bool stale = key != c.key;
	double now = 0.0;
	if (!stale && o->frame >= 0 && o->frame < static_cast<int>(c.values.size()) &&
		e->get_effect_track_value(o->effect_handle, item->name, offset + o->frame, &now))
		stale = !same_value(c.values[static_cast<size_t>(o->frame)], now);
	if (stale) {
		c.key = key;
		c.values.clear();
		for (int f = 0; f < frames; f++) {
			double value = 0.0;
			if (!e->get_effect_track_value(o->effect_handle, item->name, offset + f, &value)) break;
			c.values.push_back(value);
		}
		c.moving = std::any_of(c.values.begin(), c.values.end(), [&](double x) { return !same_value(x, c.values[0]); });
		log::verbose(L"動きの跡：\"%ls\" を %d フレーム読んだ（%ls）", item->name, static_cast<int>(c.values.size()), c.moving ? L"動きあり" : L"動きなし");
	}
	return c.moving && c.values.size() >= 2 ? &c.values : nullptr;
}

// 変わった量 way（足していった物）が同じくらいになるように、多くて most 個を選ぶ（間は直線でつなぐ）。最初と最後は必ず入る
std::vector<size_t> pick_keys(const std::vector<double>& way, int most, double least) {
	std::vector<size_t> out;
	const double gap = std::max(way.back() / (most - 1), least);
	double next = 0.0;
	for (size_t f = 0; f < way.size(); f++) {
		if (way[f] < next && f + 1 < way.size()) continue;
		out.push_back(f);
		next = way[f] + gap;
	}
	return out;
}

} // namespace

Motion read_motion(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s, const FrameClock& clock, const std::function<double(double)>& sec_to_t, double delay) {
	Motion out;
	// 進行度が止まっているときは時間が流れないので、今のフレームの状態で計算する
	if (!s.trail || (s.drive == ui::kDriveProgress && !clock.per_full)) return out;
	const auto& ui = ui::items();
	const std::string sections = sections_key(v);
	using Track = const std::vector<double>*;
	auto read = [&](bool on, const FILTER_ITEM_TRACK* item) -> Track { return on ? moving_track(v, d, item, sections) : nullptr; };
	// 始点
	const bool points = s.source == ui::kSourcePoints, noise = s.source == ui::kSourceNoise, bright = s.source == ui::kSourceBrightness;
	struct PointTracks {
		Track x = nullptr, y = nullptr, radius = nullptr, delay = nullptr;
		bool any() const { return x || y || radius || delay; }
	} tracks[ui::kMaxPoints];
	bool move_points = false;
	for (int k = 0; k < s.point_count && points; k++) {
		const auto& u = ui.point[k];
		tracks[k] = PointTracks{ read(true, u.x), read(true, u.y), read(true, u.radius), read(true, u.delay) };
		move_points = move_points || tracks[k].any();
	}
	const Track n_duration = read(noise, ui.noise_duration), n_complexity = read(noise, ui.noise_complexity), n_evolution = read(noise, ui.noise_evolution),
				n_scale = read(noise, ui.noise_scale), n_x = read(noise, ui.noise_x), n_y = read(noise, ui.noise_y), n_contrast = read(noise, ui.noise_contrast);
	const Track v_duration = read(bright, ui.value_duration), v_contrast = read(bright, ui.value_contrast);
	const Track angle = read(s.source == ui::kSourceEdge && s.edge_kind == ui::kEdgeDirection, ui.edge_angle);
	const bool move_seeds = n_duration || n_complexity || n_evolution || n_scale || n_x || n_y || n_contrast || v_duration || v_contrast || angle;
	// 速度マップ
	const Track t_complexity = read(s.map_turbulence, ui.turb_complexity), t_evolution = read(s.map_turbulence, ui.turb_evolution),
				t_scale = read(s.map_turbulence, ui.turb_scale), t_brightness = read(s.map_turbulence, ui.turb_brightness),
				t_contrast = read(s.map_turbulence, ui.turb_contrast);
	const bool move_turbulence = t_complexity || t_evolution || t_scale || t_brightness || t_contrast;
	const Track b_blur = read(s.map_border, ui.map_border_blur), b_erode = read(s.map_border, ui.map_border_erode);
	const bool edges = s.map_flow && s.flow.outline == Outline::Edges;
	const Track f_threshold = read(s.map_flow, ui.flow_threshold), f_smooth = read(edges, ui.flow_smoothness), f_lines = read(s.map_flow, ui.flow_lines),
				f_width = read(s.map_flow, ui.flow_line_width), f_inset = read(s.map_flow, ui.flow_inset), f_soft = read(s.map_flow, ui.flow_softness);
	const bool move_border = b_blur || b_erode, move_flow = f_threshold || f_smooth || f_lines || f_width || f_inset || f_soft;
	const Track influence = read(s.map_border || s.map_flow || s.map_turbulence || s.map_layer > 0 || s.map_image, ui.map_influence);
	// 別のレイヤーの位置
	const double fps = fps_of(v);
	const bool screen = s.layer_place == ui::kPlaceScreen;
	const std::vector<Placement>* source_pose = s.source == ui::kSourceLayer ? layer_poses(v, d, kLayerSource, s.layer, screen, fps) : nullptr;
	const std::vector<Placement>* map_pose = layer_poses(v, d, kLayerSpeedMap, s.map_layer, screen, fps);
	if (!move_points && !move_seeds && !move_turbulence && !move_border && !move_flow && !influence && !source_pose && !map_pose) return out;

	// 使うのは100%になるまでと、ループの1周期の中だけ
	const int total = std::max(v->object->frame_total, 1);
	std::vector<double> time;
	for (int f = 0; f < total; f++) {
		const double sec = f / fps;
		if (f > 0 && s.loop != ui::kLoopNone && sec > s.loop_period) break;
		const double t = clock.t_at(sec, 1.0);
		if (f > 0 && clock.per_full && t >= 1.0) break;
		time.push_back(t);
	}
	const size_t n = time.size();
	out.ratio = clock.per_full;
	auto when = [&](double t) { return out.ratio ? TrailTime{ 0.0, t } : TrailTime{ t, 0.0 }; };
	auto at = [n](const std::vector<double>* track, double fixed, double frame) {
		if (!track) return fixed;
		const double x = std::clamp(frame, 0.0, static_cast<double>(std::min(n, track->size()) - 1));
		const size_t i = static_cast<size_t>(x), j = std::min(i + 1, track->size() - 1);
		return (*track)[i] + ((*track)[j] - (*track)[i]) * (x - static_cast<double>(i));
	};
	auto whole = [&](Track track, int fixed, double frame) { return static_cast<int>(std::lround(at(track, fixed, frame))); };
	auto differ = [](double a, double b, double unit) { return std::abs(a - b) / unit; };
	if (move_points) {
		for (int k = 0; k < s.point_count; k++) {
			const auto& p = s.points[k];
			const PointTracks& u = tracks[k];
			out.trails.emplace_back();
			Trail& trail = out.trails.back();
			if (!u.any()) {
				trail.push_back(TrailPoint{ p.x, p.y, p.radius, sec_to_t(p.delay), 0.0 });
				continue;
			}
			// 遅延のある点は、その時にいる所から始まる。遅延が動くときは、時刻が遅延に追いついた所から
			double first = std::min(p.delay * fps, static_cast<double>(n - 1));
			if (u.delay) {
				auto rest = [&](size_t f) { return static_cast<double>(f) - at(u.delay, p.delay, static_cast<double>(f)) * fps; };
				size_t f = 0;
				while (f + 1 < n && rest(f) < 0.0) f++;
				first = static_cast<double>(f);
				if (f > 0 && rest(f) >= 0.0) first -= rest(f) / (rest(f) - rest(f - 1));
			}
			auto add = [&](double frame) {
				const size_t i = static_cast<size_t>(frame), j = std::min(i + 1, n - 1);
				const double t = time[i] + (time[j] - time[i]) * (frame - static_cast<double>(i));
				trail.push_back(TrailPoint{ at(u.x, p.x, frame), at(u.y, p.y, frame), std::max(at(u.radius, p.radius, frame), 0.0), out.ratio ? 0.0 : t, out.ratio ? t : 0.0 });
			};
			add(first);
			for (size_t f = static_cast<size_t>(first) + 1; f < n; f++) add(static_cast<double>(f));
		}
	}
	if (n < 2) return out;
	if (move_seeds) {
		std::vector<SeedFrame> all;
		std::vector<double> way(1, 0.0);
		for (size_t i = 0; i < n; i++) {
			const double f = static_cast<double>(i);
			SeedFrame q;
			q.at = when(time[i]);
			q.noise = s.noise;
			q.noise.duration = std::max(at(n_duration, s.noise.duration, f), 0.0);
			q.noise.complexity = whole(n_complexity, s.noise.complexity, f);
			q.noise.evolution = at(n_evolution, s.noise.evolution, f);
			q.noise.scale = std::max(at(n_scale, s.noise.scale, f), 1.0);
			q.noise.offset_x = at(n_x, s.noise.offset_x, f);
			q.noise.offset_y = at(n_y, s.noise.offset_y, f);
			q.noise.contrast = at(n_contrast, s.noise.contrast, f);
			q.value_duration = std::max(at(v_duration, s.value_duration, f), 0.0);
			q.value_contrast = std::max(at(v_contrast, s.value_contrast, f), 0.0);
			q.edge_angle = at(angle, s.edge_angle, f);
			if (i > 0) {
				const SeedFrame& b = all.back();
				way.push_back(way.back() + differ(q.noise.evolution, b.noise.evolution, 360.0) + std::abs(std::log(q.noise.scale / b.noise.scale)) * 2.0 +
							  std::hypot(q.noise.offset_x - b.noise.offset_x, q.noise.offset_y - b.noise.offset_y) / q.noise.scale * 2.0 +
							  differ(q.noise.contrast, b.noise.contrast, 200.0) + differ(q.noise.complexity, b.noise.complexity, 2.0) +
							  differ(q.noise.duration, b.noise.duration, 2.0) + differ(q.value_duration, b.value_duration, 2.0) +
							  differ(q.value_contrast, b.value_contrast, 200.0) + differ(q.edge_angle, b.edge_angle, 45.0));
			}
			all.push_back(q);
		}
		for (size_t i : pick_keys(way, 64, 0.03)) out.seeds.push_back(all[i]);
	}
	if (move_turbulence) {
		std::vector<TurbulenceFrame> all;
		std::vector<double> way(1, 0.0);  // 模様が変わった量（足していった物）
		for (size_t i = 0; i < n; i++) {
			const double f = static_cast<double>(i);
			TurbulenceFrame q;
			q.t = out.ratio ? 0.0 : time[i];
			q.u = out.ratio ? time[i] : 0.0;
			q.params = s.turbulence;
			q.params.complexity = whole(t_complexity, s.turbulence.complexity, f);
			q.params.evolution = at(t_evolution, s.turbulence.evolution, f);
			q.params.scale = std::max(at(t_scale, s.turbulence.scale, f), 1.0);
			q.params.brightness = t_brightness ? at(t_brightness, 0.0, f) / 100.0 : s.turbulence.brightness;
			q.params.contrast = at(t_contrast, s.turbulence.contrast, f);
			if (i > 0) {
				const auto& b = all.back().params;
				way.push_back(way.back() + std::abs(q.params.evolution - b.evolution) / 360.0 + std::abs(std::log(q.params.scale / b.scale)) * 2.0 +
							  std::abs(q.params.brightness - b.brightness) + std::abs(q.params.contrast - b.contrast) / 200.0 +
							  std::abs(q.params.complexity - b.complexity) * 0.5);
			}
			all.push_back(q);
		}
		for (size_t i : pick_keys(way, 40, 0.08)) out.turbulence.push_back(all[i]);
	}
	if (move_border || move_flow) {
		out.move_border = move_border;
		out.move_flow = move_flow;
		std::vector<MapFrame> all;
		std::vector<double> way(1, 0.0);
		for (size_t i = 0; i < n; i++) {
			const double f = static_cast<double>(i);
			MapFrame q;
			q.at = when(time[i]);
			q.border = BorderSlowParams{ at(b_blur, s.border_slow.blur, f), at(b_erode, s.border_slow.erode, f) };
			q.flow = s.flow;
			if (f_threshold) q.flow.threshold = at(f_threshold, 0.0, f) / 100.0;
			q.flow.smoothness = at(f_smooth, s.flow.smoothness, f);
			q.flow.lines = whole(f_lines, s.flow.lines, f);
			if (f_width) q.flow.line_width = at(f_width, 0.0, f) / 100.0;
			q.flow.inset = at(f_inset, s.flow.inset, f);
			if (f_soft) q.flow.softness = at(f_soft, 0.0, f) / 100.0;
			if (i > 0) {
				const MapFrame& b = all.back();
				way.push_back(way.back() + differ(q.border.blur, b.border.blur, 40.0) + differ(q.border.erode, b.border.erode, 20.0) +
							  differ(q.flow.threshold, b.flow.threshold, 0.5) + differ(q.flow.smoothness, b.flow.smoothness, 10.0) + differ(q.flow.lines, b.flow.lines, 2.0) +
							  differ(q.flow.line_width, b.flow.line_width, 0.5) + differ(q.flow.inset, b.flow.inset, 20.0) + differ(q.flow.softness, b.flow.softness, 0.5));
			}
			all.push_back(q);
		}
		for (size_t i : pick_keys(way, 32, 0.08)) out.maps.push_back(all[i]);
	}
	if (influence)
		for (size_t i = 0; i < n; i++) out.influence.push_back(InfluenceFrame{ when(time[i]), at(influence, s.map_influence, static_cast<double>(i)) });
	auto poses = [&](const std::vector<Placement>* place, std::vector<PoseFrame>& to) {
		if (!place) return;
		for (int f = 0; f < total; f++) {
			// 画面のフレーム g に、このオブジェクトの時計は f − 遅延。逆再生では、画面のフレームが逆から来る
			const double sec = f / fps - delay;
			if (sec > 0.0 && std::ceil(sec * fps - 1e-6) >= static_cast<double>(n)) break;
			const int g = s.reverse ? total - 1 - f : f;
			to.push_back(PoseFrame{ when(clock.t_at(std::max(sec, 0.0), 1.0)), (*place)[static_cast<size_t>(g)] });
		}
	};
	poses(source_pose, out.source_poses);
	poses(map_pose, out.map_poses);
	return out;
}

namespace {

void add_time(Hasher& h, const TrailTime& at) {
	h.add(at.t);
	h.add(at.u);
}
void add_poses(Hasher& h, const std::vector<PoseFrame>& poses) {
	h.add(poses.size());
	for (const PoseFrame& f : poses) {
		add_time(h, f.at);
		const double value[7] = { f.place.on ? 1.0 : 0.0, f.place.m[0], f.place.m[1], f.place.m[2], f.place.m[3], f.place.x, f.place.y };
		h.add(value);
	}
}

} // namespace

uint64_t source_motion_hash(const Motion& m) {
	Hasher h(5);
	h.add(m.ratio);
	h.add(m.trails.size());
	for (const Trail& trail : m.trails) {
		h.add(trail.size());
		h.add_bytes(trail.data(), trail.size() * sizeof(TrailPoint));  // 倍精度の数だけなので、隙間は無い
	}
	h.add(m.seeds.size());
	for (const SeedFrame& f : m.seeds) {
		add_time(h, f.at);
		const NoiseSeedParams& p = f.noise;
		const double value[11] = { p.duration, static_cast<double>(p.complexity), p.evolution, p.scale, p.offset_x, p.offset_y, p.contrast, static_cast<double>(p.seed),
								   f.value_duration, f.value_contrast, f.edge_angle };
		h.add(value);
	}
	add_poses(h, m.source_poses);
	return h.value();
}

uint64_t map_motion_hash(const Motion& m) {
	Hasher h(6);
	h.add(m.ratio);
	h.add(m.turbulence.size());
	for (const TurbulenceFrame& f : m.turbulence) {
		const double value[8] = { f.t, f.u, f.params.evolution, f.params.scale, f.params.brightness, f.params.contrast, static_cast<double>(f.params.complexity), static_cast<double>(f.params.seed) };
		h.add(value);
	}
	h.add(m.maps.size());
	h.add(m.move_border);
	h.add(m.move_flow);
	for (const MapFrame& f : m.maps) {
		add_time(h, f.at);
		const FlowParams& p = f.flow;
		const double value[10] = { f.border.blur, f.border.erode, static_cast<double>(p.outline), p.threshold, p.smoothness, static_cast<double>(p.lines), p.line_width, p.inset, p.softness, p.invert ? 1.0 : 0.0 };
		h.add(value);
	}
	add_poses(h, m.map_poses);
	h.add(m.influence.size());
	for (const InfluenceFrame& f : m.influence) {
		add_time(h, f.at);
		h.add(f.influence);
	}
	return h.value();
}

} // namespace af2
