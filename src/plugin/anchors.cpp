#include "anchors.h"

#include <algorithm>

#include "items.h"
#include "log.h"

namespace af2::anchors {

namespace {

// 中間点があるとき、ドラッグで書き換える値の番号を決める（未確認事項4）
// 選択中の区間番号を使い、トラックの値の数を超えないようにする
int value_index_for_drag(ANCHOR_SECTION* anchor, LPCWSTR item_name) {
	int section = -1;
	TRACK_INFO info{};
	bool has_info = false;
	if (anchor->edit) {
		if (anchor->edit->get_focus_object_section) section = anchor->edit->get_focus_object_section();
		if (anchor->edit->get_effect_track_info && anchor->effect) {
			has_info = anchor->edit->get_effect_track_info(anchor->effect, item_name, &info, sizeof(info));
		}
	}
	int index = 0;
	if (has_info && info.param_num > 1 && section >= 0) index = std::min(section, info.param_num - 1);

	// 同じ状態が続く間はログを繰り返さない
	static int last_section = -2, last_num = -2, last_index = -2;
	if (section != last_section || info.param_num != last_num || index != last_index) {
		last_section = section;
		last_num = info.param_num;
		last_index = index;
		log::info(L"[AutoFill2] アンカー：項目=%ls 情報=%ls 選択中の区間=%d 値の数=%d 移動方法=%ls 書き込む番号=%d", item_name,
				  has_info ? L"取得" : L"取得失敗", section, info.param_num, info.mode ? info.mode : L"(なし)", index);
	}
	return index;
}

void on_drag_point(ANCHOR_SECTION* anchor) {
	const auto& ui = ui::items();
	int k = anchor->index;
	if (k < 0 || k >= ui::kMaxPoints) return;
	const auto& p = ui.point[k];
	int index = value_index_for_drag(anchor, p.x->name);
	anchor->set_filter_item_track_value(p.x, index, anchor->x);
	anchor->set_filter_item_track_value(p.y, index, anchor->y);
}

} // namespace

void set_point_anchors(FILTER_PROC_VIDEO* video) {
	if (!video->anchor) return;
	const auto& ui = ui::items();
	if (ui.source->value != ui::kSourcePoints) return;
	const auto& p = ui.point[0];
	video->anchor->set_anchor_move_point(0, static_cast<float>(p.x->value), static_cast<float>(p.y->value), 0.0f, 0,
										 &on_drag_point);
}

} // namespace af2::anchors
