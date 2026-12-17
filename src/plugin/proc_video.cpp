// 描画の流れ（docs/01_構成案.md 2章）。S0は素通し＋余白＋アンカー
#include "proc_video.h"

#include <algorithm>

#include "anchors.h"
#include "core/margin.h"
#include "diag.h"
#include "effect_data.h"
#include "gpu.h"
#include "items.h"
#include "log.h"

#ifndef AF2_DIAG
#define AF2_DIAG 0
#endif

namespace af2 {

bool proc_video(FILTER_PROC_VIDEO* video) {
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
		FillMargin fills[ui::kMaxFills];
		const int n = std::clamp(ui.fill_count->value, 1, ui::kMaxFills);
		for (int k = 0; k < n; k++) {
			const auto& f = ui.fill[k];
			fills[k] = FillMargin{ f.grow->value, f.blur->value, f.displace->value };
		}
		const int margin = compute_margin(fills, n, ui.edge_blur->value, video->object->is_filter_object());
		if (auto* data = static_cast<EffectData*>(video->userdata)) {
			std::lock_guard<std::mutex> lock(data->mutex);
			if (data->last_margin != margin) {
				data->last_margin = margin;
				log::info(L"[AutoFill2] 余白：%dpx（元の大きさ=%dx%d、塗りの数=%d、フィルタオブジェクト=%ls）", margin, w, h, n,
						  video->object->is_filter_object() ? L"はい" : L"いいえ");
			}
		}
		if (margin > 0) gpu::pad_object(video, w, h, margin);
	}

	anchors::set_point_anchors(video);
	return true;
}

} // namespace af2
