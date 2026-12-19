#include "anchors.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "items.h"
#include "log.h"

namespace af2::anchors {

namespace {

// 中間点があるとき、ドラッグで書き換える値の番号を決める（未確認事項4）
// 実機1回目：TRACK_INFO::param_num は中間点があっても0で、番号0では前の区間が動いた。
// そこで選択中の区間番号をそのまま使う（区間の数を超えないようにする）。合っているかは実機で確認中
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
	int section_num = -1;
	if (anchor->edit && anchor->edit->get_object_section_num && anchor->object)
		section_num = anchor->edit->get_object_section_num(anchor->object);
	int index = 0;
	if (section > 0 && section_num > 0) index = std::min(section, section_num - 1);

	// 同じ状態が続く間はログを繰り返さない
	static int last_section = -2, last_num = -2, last_index = -2, last_section_num = -2;
	if (section != last_section || info.param_num != last_num || index != last_index || section_num != last_section_num) {
		last_section = section;
		last_num = info.param_num;
		last_index = index;
		last_section_num = section_num;
		wchar_t values[256] = L"";
		if (has_info && info.param) {
			int pos = 0;
			for (int i = 0; i < info.param_num && i < 8 && pos < 200; i++)
				pos += std::swprintf(values + pos, 256 - pos, L"%ls%.1f", i ? L"," : L"", info.param[i]);
		}
		log::info(L"[AutoFill2] アンカー：項目=%ls 情報=%ls 区間の数=%d 選択中の区間=%d 値の数=%d 値=[%ls] 移動方法=%ls 書き込む番号=%d",
				  item_name, has_info ? L"取得" : L"取得失敗", section_num, section, info.param_num, values,
				  info.mode ? info.mode : L"(なし)", index);
	}
	return index;
}

constexpr int kNoiseAnchor = 10;  // ノイズ始点の位置のアンカー番号

void on_drag_point(ANCHOR_SECTION* anchor) {
	const auto& ui = ui::items();
	const int k = anchor->index;
	FILTER_ITEM_TRACK* tx = nullptr;
	FILTER_ITEM_TRACK* ty = nullptr;
	if (k >= 0 && k < ui::kMaxPoints) {
		tx = ui.point[k].x;
		ty = ui.point[k].y;
	} else if (k == kNoiseAnchor) {
		tx = ui.noise_x;
		ty = ui.noise_y;
	}
	if (!tx || !ty) return;
	const int index = value_index_for_drag(anchor, tx->name);
	anchor->set_filter_item_track_value(tx, index, anchor->x);
	anchor->set_filter_item_track_value(ty, index, anchor->y);
}

constexpr int kLineAnchorBase = 100;  // 線ブリッジの端のアンカー番号（100 + 線の番号×2 + 端）

// 線ブリッジの端をドラッグ：汎用データの value を直接書き換える（アンカーのコールバック内では書き換えてよいとSDKにある。Undoは未確認）
void on_drag_line(ANCHOR_SECTION* anchor) {
	auto* data = ui::items().bridge_data;
	if (!data || !data->value || data->size < static_cast<int>(sizeof(ui::BridgeLines))) return;
	auto& lines = *data->value;
	const int k = anchor->index - kLineAnchorBase;
	const int line = k / 2;
	if (k < 0 || line >= std::clamp(lines.count, 0, ui::BridgeLines::kMaxLines)) return;
	auto& l = lines.lines[line];
	if (k % 2 == 0) {
		l.x0 = anchor->x;
		l.y0 = anchor->y;
	} else {
		l.x1 = anchor->x;
		l.y1 = anchor->y;
	}
}

// 半径の円（32角形）
void draw_circle(ANCHOR_HANDLE* a, float cx, float cy, float r) {
	if (!a->set_anchor_line || !(r > 0.5f)) return;
	constexpr int kSegments = 32;
	constexpr float kTau = 6.28318530718f;
	for (int i = 0; i < kSegments; i++) {
		const float a0 = kTau * i / kSegments, a1 = kTau * (i + 1) / kSegments;
		a->set_anchor_line(cx + r * std::cos(a0), cy + r * std::sin(a0), 0.0f, cx + r * std::cos(a1), cy + r * std::sin(a1), 0.0f, 0);
	}
}

} // namespace

void set_point_anchors(FILTER_PROC_VIDEO* video) {
	auto* a = video->anchor;
	if (!a || !a->set_anchor_move_point) return;
	const auto& ui = ui::items();
	if (ui.source->value == ui::kSourcePoints) {
		const int n = std::clamp(ui.point_count->value, 1, ui::kMaxPoints);
		for (int k = 0; k < n; k++) {
			const auto& p = ui.point[k];
			const float x = static_cast<float>(p.x->value), y = static_cast<float>(p.y->value);
			a->set_anchor_move_point(k, x, y, 0.0f, 0, &on_drag_point);
			draw_circle(a, x, y, static_cast<float>(p.radius->value));
		}
	} else if (ui.source->value == ui::kSourceNoise) {
		a->set_anchor_move_point(kNoiseAnchor, static_cast<float>(ui.noise_x->value), static_cast<float>(ui.noise_y->value), 0.0f, 0,
								 &on_drag_point);
	}
	// 線ブリッジ（「ブリッジ::線」がオンのとき）
	const auto* data = ui.bridge_data;
	if (ui.bridge_lines->value && data && data->value && data->size >= static_cast<int>(sizeof(ui::BridgeLines))) {
		const int n = std::clamp(data->value->count, 0, ui::BridgeLines::kMaxLines);
		for (int i = 0; i < n; i++) {
			const auto& l = data->value->lines[i];
			a->set_anchor_move_point(kLineAnchorBase + i * 2, l.x0, l.y0, 0.0f, 0, &on_drag_line);
			a->set_anchor_move_point(kLineAnchorBase + i * 2 + 1, l.x1, l.y1, 0.0f, 0, &on_drag_line);
			if (a->set_anchor_line) a->set_anchor_line(l.x0, l.y0, 0.0f, l.x1, l.y1, 0.0f, 0);
		}
	}
}

} // namespace af2::anchors
