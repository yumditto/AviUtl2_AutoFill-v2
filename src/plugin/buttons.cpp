#include "buttons.h"

#include <algorithm>

#include "items.h"
#include "log.h"

namespace af2::buttons {

namespace {

// 線データの設定名。エイリアスファイルのキーの名称が「設定名そのまま」か「最後の::のあと」かは未確認（docs/05 #19）。
// まず設定名そのままで読み、読めなければ短い名前を試す。読めた方をログに出す
constexpr LPCWSTR kDataNames[] = { L"ブリッジ::線データ", L"線データ" };

struct Target {
	EFFECT_HANDLE effect = nullptr;
	LPCWSTR name = nullptr;
};

// 押されたエフェクトと線データを読む。読めなければ false
bool read_lines(const wchar_t* label, EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, Target& target, ui::BridgeLines& lines) {
	if (!edit || !object || !edit->find_effect || !edit->get_effect_data_value || !edit->set_effect_data_value) {
		log::warn(L"[AutoFill2] ボタン「%ls」：編集の関数が使えない", label);
		return false;
	}
	target.effect = edit->find_effect(object, effect);
	if (!target.effect) {
		log::warn(L"[AutoFill2] ボタン「%ls」：エフェクト\"%ls\"が見つからない", label, effect ? effect : L"(null)");
		return false;
	}
	for (LPCWSTR name : kDataNames) {
		const int size = edit->get_effect_data_value(target.effect, name, nullptr, 0);
		if (size <= 0) continue;
		target.name = name;
		lines = ui::BridgeLines{};
		if (size >= static_cast<int>(sizeof(ui::BridgeLines))) {
			edit->get_effect_data_value(target.effect, name, &lines, sizeof(lines));
			lines.count = std::clamp(lines.count, 0, ui::BridgeLines::kMaxLines);
		}
		log::info(L"[AutoFill2] ボタン「%ls」：線データ（\"%ls\"、%d バイト）を読んだ。線の数=%d", label, name, size, lines.count);
		return true;
	}
	// まだ一度も保存されていないときは大きさ0かもしれない（未確認）。そのときは設定名そのままで書く
	target.name = kDataNames[0];
	lines = ui::BridgeLines{};
	log::info(L"[AutoFill2] ボタン「%ls」：線データを読めなかった（空として扱う）", label);
	return true;
}

void write_lines(const wchar_t* label, EDIT_SECTION* edit, const Target& target, ui::BridgeLines& lines) {
	const bool ok = edit->set_effect_data_value(target.effect, target.name, &lines, sizeof(lines));
	if (ok) log::info(L"[AutoFill2] ボタン「%ls」：線データを書いた（\"%ls\"）。線の数=%d", label, target.name, lines.count);
	else log::warn(L"[AutoFill2] ボタン「%ls」：線データを書けなかった（\"%ls\"）", label, target.name);
}

} // namespace

void on_add_bridge_line(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	Target target;
	ui::BridgeLines lines;
	if (!read_lines(L"線を追加", edit, object, effect, target, lines)) return;
	if (lines.count >= ui::BridgeLines::kMaxLines) {
		log::warn(L"[AutoFill2] ボタン「線を追加」：線は%d本までです", ui::BridgeLines::kMaxLines);
		return;
	}
	// 画像の中央付近に横向きの線。重ならないよう、本数に応じて少し下へずらす
	const float y = static_cast<float>((lines.count % 8) * 20);
	lines.lines[lines.count] = ui::BridgeLines::Line{ -50.0f, y, 50.0f, y };
	lines.count++;
	write_lines(L"線を追加", edit, target, lines);
}

void on_remove_bridge_line(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	Target target;
	ui::BridgeLines lines;
	if (!read_lines(L"線を削除", edit, object, effect, target, lines)) return;
	if (lines.count <= 0) {
		log::info(L"[AutoFill2] ボタン「線を削除」：消す線がない");
		return;
	}
	lines.count--;
	lines.lines[lines.count] = ui::BridgeLines::Line{};
	write_lines(L"線を削除", edit, target, lines);
}

void on_apply_preset(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item) {
	// S7で実装する
	log::info(L"[AutoFill2] ボタン「適用」 edit=%ls object=%ls effect=\"%ls\" item=\"%ls\"", edit ? L"あり" : L"なし", object ? L"あり" : L"なし",
			  effect ? effect : L"(null)", item ? item : L"(null)");
}

} // namespace af2::buttons
