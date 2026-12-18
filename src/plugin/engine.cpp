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
#include <string>
#include <vector>

#include "core/arrival.h"
#include "core/fmm.h"
#include "core/half.h"
#include "core/hash.h"
#include "core/image.h"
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
struct Settings {
	int drive = ui::kDriveSpeed;
	double speed = 0.0;
	double progress = 0.0;
	double x = 0.0, y = 0.0, radius = 0.0, delay = 0.0;
	double border = 1.0;  // 0〜1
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
	s.x = ui.point[0].x->value;
	s.y = ui.point[0].y->value;
	s.radius = ui.point[0].radius->value;
	s.delay = ui.point[0].delay->value;
	s.border = ui.border_strength->value / 100.0;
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

} // namespace

bool render(FILTER_PROC_VIDEO* v) {
	auto* d = static_cast<EffectData*>(v->userdata);
	if (!d) return false;
	int w = 0, h = 0;
	if (!v->get_image_resource_size(L"object", &w, &h) || w <= 0 || h <= 0) return false;
	const Settings s = read_settings();
	std::lock_guard<std::mutex> lock(d->mutex);

	// 1. 速度の表と、遅延を t に直す
	const SpeedTable& table = speed_table(v, d, s);
	const double t0 = s.drive == ui::kDriveSpeed ? table.t_at_sec(s.delay) : s.delay * s.speed;

	// 2. 入力のアルファ → キー → T
	std::vector<PIXEL_RGBA> pixels(static_cast<size_t>(w) * static_cast<size_t>(h));
	v->get_image_data(pixels.data());
	std::vector<uint8_t> alpha8(pixels.size());
	for (size_t i = 0; i < pixels.size(); i++) alpha8[i] = pixels[i].a;
	Hasher hs(1);
	hs.add(w);
	hs.add(h);
	hs.add_bytes(alpha8.data(), alpha8.size());
	hs.add(s.border);
	hs.add(s.x);
	hs.add(s.y);
	hs.add(s.radius);
	hs.add(t0);
	const uint64_t key = hs.value();

	ArrivalCache& c = cache_slot(d, v->object->index);
	if (!c.valid || c.key != key || c.width != w || c.height != h) {
		const auto start = std::chrono::steady_clock::now();
		ImageF alpha(w, h), speed, t;
		for (size_t i = 0; i < alpha8.size(); i++) alpha.pixels[i] = alpha8[i] / 255.0f;
		speed_from_alpha(alpha, s.border, speed);
		Source src{ s.x + w * 0.5, s.y + h * 0.5, std::max(s.radius, 0.0), t0 };
		const bool moved = snap_to_opaque(alpha, src.x, src.y);
		const FmmStats st = fast_marching(speed, { src }, t);
		pack_arrival(t, speed, c.packed);
		c.visible_t_max = visible_t_max(alpha, t);
		c.key = key;
		c.width = w;
		c.height = h;
		c.valid = true;
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		log::info(L"[AutoFill2] 到達時間を計算：%dx%d 届いた=%d px Tの最大=%.1f 始点=(%.1f,%.1f)%ls 個別=%d %.1f ms", w, h, st.known,
				  st.t_max, src.x - w * 0.5, src.y - h * 0.5, moved ? L"（透明なので近い所へ）" : L"", v->object->index, ms);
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
	if (!v->set_image_resource_data(kArrival, c.packed.data.data(), w, h, w * 8, INPUT_PIXEL_FORMAT::HF64)) {
		log::warn(L"[AutoFill2] 描画：Tの送信に失敗");
		v->release_image_resource(kSrc);
		return false;
	}
	struct Params {
		float t_now, t_scale, t_vis_max;
		int view, antialias, unused[3];
	} params = { static_cast<float>(t_now), c.packed.scale, c.visible_t_max, s.view == ui::kViewArrival ? 1 : 0, s.antialias ? 1 : 0,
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
