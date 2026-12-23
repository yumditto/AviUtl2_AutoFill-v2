// 描画の流れ（docs/01_構成案.md 2章）。S1：余白 → 塗り（engine.cpp）→ アンカー
#include "proc_video.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <mutex>

#include "af2_version.h"
#include "anchors.h"
#include "core/margin.h"
#include "diag.h"
#include "effect_data.h"
#include "engine.h"
#include "gpu.h"
#include "items.h"
#include "layers.h"
#include "log.h"
#include "settings.h"

#ifndef AF2_DIAG
#define AF2_DIAG 0
#endif

namespace af2 {

bool proc_video(FILTER_PROC_VIDEO* video) {
	// 困ったときに版が分かるよう、最初の描画で1回だけ出す
	static std::once_flag version_logged;
	std::call_once(version_logged, [] {
		log::info(L"version %ls（本体のバージョン番号 %lu、設定項目 %d 個）", AF2_VERSION_STRING, static_cast<unsigned long>(g_host_version),
				  ui::item_count());
	});
#if AF2_DIAG
	diag::run_once(video);
	if (auto* data = static_cast<EffectData*>(video->userdata)) {
		std::lock_guard<std::mutex> lock(data->mutex);
		diag::log_object_once(video, &data->object_logged);
	}
#endif
	const auto& ui = ui::items();
	const int w = video->object->width;
	const int h = video->object->height;

	if (w > 0 && h > 0) {
		auto* data = static_cast<EffectData*>(video->userdata);
		// 絵の切りかえ（S15）：次の絵を先に読み、はみ出す分も余白に足す
		SwitchImage next;
		if (data && ui.switch_layer->value > 0.0) {
			std::lock_guard<std::mutex> lock(data->mutex);
			next = read_switch_layer(video, data, static_cast<int>(std::lround(ui.switch_layer->value)), ui.layer_place->value);
		}
		FillMargin fills[ui::kMaxFills + 4];
		const int n = std::clamp(ui.fill_count->value, 1, ui::kMaxFills);
		for (int k = 0; k < n; k++) {
			const auto& f = ui.fill[k];
			// 形を保つ塗りは形の外に出ないので余白に効かない（オフの塗りも）
			fills[k] = f.keep_shape->value || !f.on->value ? FillMargin{} : FillMargin{ f.grow->value, f.blur->value, f.displace->value };
		}
		// 先端の縁取りの光（S10）は形の外にも広がる
		int n_margin = n;
		if (ui.line_width->value > 0.0 && ui.line_glow->value > 0.0) fills[n_margin++] = FillMargin{ 0.0, ui.line_glow->value, 0.0 };
		// 先端の光（S13）のにじみと筋も、形の外に出す分だけ広げる
		if (ui.light_amount->value > 0.0 && ui.light_spill->value > 0.0) {
			const double streak = ui.light_streak->value > 0.0 ? ui.light_streak_length->value : 0.0;
			fills[n_margin++] = FillMargin{ 0.0, std::max(ui.light_spread->value, streak), 0.0 };
		}
		// かけら・粒（S15）が飛ぶ分
		const Settings s = read_settings();
		if (s.shard.size > 0.0)
			fills[n_margin++] = FillMargin{ s.shard.size + (s.shard_pose.fly ? s.shard_pose.distance : 0.0), 0.0, 0.0 };
		if (s.grain.amount > 0.0) fills[n_margin++] = FillMargin{ grain_reach(s.grain), 0.0, 0.0 };
		// 先端のゆがみ（S12）は、塗りの上からさらにずらす
		const double spread = ui.edge_blur->value + std::max(ui.warp_amount->value, 0.0);
		const int margin = compute_margin(fills, n_margin, spread, video->object->is_filter_object());
		if (data) {
			std::lock_guard<std::mutex> lock(data->mutex);
			// 余白に効く値（塗り1〜5のぼかし）が変わったときもログに出す
			double sum = margin;
			for (int k = 0; k < ui::kMaxFills; k++) sum = sum * 31.0 + ui.fill[k].blur->value;
			if (data->last_margin != margin || data->last_margin_inputs != sum) {
				data->last_margin = margin;
				data->last_margin_inputs = sum;
				log::verbose(L"余白：%dpx（元の大きさ=%dx%d、塗りの数=%d、フィルタオブジェクト=%ls、ぼかし=塗り1 %.1f／2 %.1f／3 %.1f／4 %.1f／5 %.1f）",
						  margin, w, h, n, video->object->is_filter_object() ? L"はい" : L"いいえ", ui.fill[0].blur->value,
						  ui.fill[1].blur->value, ui.fill[2].blur->value, ui.fill[3].blur->value, ui.fill[4].blur->value);
			}
		}
		int over_x = 0, over_y = 0;
		if (!video->object->is_filter_object()) next.overhang(w, h, over_x, over_y);
		const int margin_x = std::min(margin + over_x, kMaxMargin), margin_y = std::min(margin + over_y, kMaxMargin);
		if (margin_x > 0 || margin_y > 0) gpu::pad_object(video, w, h, margin_x, margin_y);
		// 例外（メモリ不足など）はAviUtl2に返さない。塗らずに元の絵のままにする
		try {
			engine::render(video, next);
		} catch (const std::exception&) {
			log::warn(L"描画を止めた（メモリ不足など）：%dx%d", w, h);
		}
		if (next.on) video->release_image_resource(kNextRaw);
	}

	anchors::set_point_anchors(video);
	return true;
}

} // namespace af2
