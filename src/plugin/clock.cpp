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

} // namespace

Motion read_motion(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s, const FrameClock& clock, const std::function<double(double)>& sec_to_t) {
	Motion out;
	const bool points = s.source == ui::kSourcePoints, turbulence = s.map_turbulence;
	// 進行度が止まっているときは時間が流れないので、今のフレームの状態で計算する
	if (!s.trail || (!points && !turbulence) || (s.drive == ui::kDriveProgress && !clock.per_full)) return out;
	const auto& ui = ui::items();
	const std::string sections = sections_key(v);
	struct PointTracks {
		const std::vector<double>*x = nullptr, *y = nullptr, *radius = nullptr;
		bool any() const { return x || y || radius; }
	} tracks[ui::kMaxPoints];
	bool move_points = false;
	for (int k = 0; k < s.point_count && points; k++) {
		const auto& u = ui.point[k];
		tracks[k] = PointTracks{ moving_track(v, d, u.x, sections), moving_track(v, d, u.y, sections), moving_track(v, d, u.radius, sections) };
		move_points = move_points || tracks[k].any();
	}
	const std::vector<double>*complexity = nullptr, *evolution = nullptr, *scale = nullptr, *brightness = nullptr, *contrast = nullptr;
	if (turbulence) {
		complexity = moving_track(v, d, ui.turb_complexity, sections);
		evolution = moving_track(v, d, ui.turb_evolution, sections);
		scale = moving_track(v, d, ui.turb_scale, sections);
		brightness = moving_track(v, d, ui.turb_brightness, sections);
		contrast = moving_track(v, d, ui.turb_contrast, sections);
	}
	const bool move_map = complexity || evolution || scale || brightness || contrast;
	if (!move_points && !move_map) return out;
	const double fps = fps_of(v);
	// 使うのは100%になるまでと、ループの1周期の中だけ
	std::vector<double> time;
	for (int f = 0; f < std::max(v->object->frame_total, 1); f++) {
		const double sec = f / fps;
		if (f > 0 && s.loop != ui::kLoopNone && sec > s.loop_period) break;
		const double t = clock.t_at(sec, 1.0);
		if (f > 0 && clock.per_full && t >= 1.0) break;
		time.push_back(t);
	}
	const size_t n = time.size();
	out.ratio = clock.per_full;
	auto at = [n](const std::vector<double>* track, double fixed, double frame) {
		if (!track) return fixed;
		const double x = std::clamp(frame, 0.0, static_cast<double>(std::min(n, track->size()) - 1));
		const size_t i = static_cast<size_t>(x), j = std::min(i + 1, track->size() - 1);
		return (*track)[i] + ((*track)[j] - (*track)[i]) * (x - static_cast<double>(i));
	};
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
			// 遅延のある点は、その時にいる所から始まる
			const double first = std::min(p.delay * fps, static_cast<double>(n - 1));
			auto add = [&](double frame) {
				const size_t i = static_cast<size_t>(frame), j = std::min(i + 1, n - 1);
				const double t = time[i] + (time[j] - time[i]) * (frame - static_cast<double>(i));
				trail.push_back(TrailPoint{ at(u.x, p.x, frame), at(u.y, p.y, frame), std::max(at(u.radius, p.radius, frame), 0.0), out.ratio ? 0.0 : t, out.ratio ? t : 0.0 });
			};
			add(first);
			for (size_t f = static_cast<size_t>(first) + 1; f < n; f++) add(static_cast<double>(f));
		}
	}
	if (move_map && n >= 2) {
		std::vector<TurbulenceFrame> all;
		std::vector<double> way(1, 0.0);  // 模様が変わった量（足していった物）
		for (size_t f = 0; f < n; f++) {
			const double frame = static_cast<double>(f);
			TurbulenceFrame q;
			q.t = out.ratio ? 0.0 : time[f];
			q.u = out.ratio ? time[f] : 0.0;
			q.params = s.turbulence;
			q.params.complexity = static_cast<int>(std::lround(at(complexity, s.turbulence.complexity, frame)));
			q.params.evolution = at(evolution, s.turbulence.evolution, frame);
			q.params.scale = std::max(at(scale, s.turbulence.scale, frame), 1.0);
			q.params.brightness = brightness ? at(brightness, 0.0, frame) / 100.0 : s.turbulence.brightness;
			q.params.contrast = at(contrast, s.turbulence.contrast, frame);
			if (f > 0) {
				const auto& b = all.back().params;
				way.push_back(way.back() + std::abs(q.params.evolution - b.evolution) / 360.0 + std::abs(std::log(q.params.scale / b.scale)) * 2.0 +
							  std::abs(q.params.brightness - b.brightness) + std::abs(q.params.contrast - b.contrast) / 200.0 +
							  std::abs(q.params.complexity - b.complexity) * 0.5);
			}
			all.push_back(q);
		}
		// 変わる量が同じになるように、多くて40枚だけ残す（間は直線でつなぐ）
		const double gap = std::max(way.back() / 39.0, 0.08);
		double next = 0.0;
		for (size_t f = 0; f < n; f++) {
			if (way[f] < next && f + 1 < n) continue;
			out.turbulence.push_back(all[f]);
			next = way[f] + gap;
		}
	}
	return out;
}

uint64_t motion_hash(const Motion& m, bool points) {
	Hasher h(5);
	h.add(m.ratio);
	if (points) {
		for (const Trail& trail : m.trails) {
			h.add(trail.size());
			h.add_bytes(trail.data(), trail.size() * sizeof(TrailPoint));  // 倍精度の数だけなので、隙間は無い
		}
	} else {
		for (const TurbulenceFrame& f : m.turbulence) {
			const double value[7] = { f.t, f.u, f.params.evolution, f.params.scale, f.params.brightness, f.params.contrast, static_cast<double>(f.params.complexity) };
			h.add(value);
		}
	}
	return h.value();
}

} // namespace af2
