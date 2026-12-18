#include "buttons.h"

#include "log.h"

namespace af2::buttons {

namespace {

// ボタンの引数の形を実機で確かめるためのログ（S0）
void log_args(const wchar_t* label, EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item) {
	log::info(L"[AutoFill2] ボタン「%ls」 edit=%ls object=%ls effect=\"%ls\" item=\"%ls\"", label, edit ? L"あり" : L"なし",
			  object ? L"あり" : L"なし", effect ? effect : L"(null)", item ? item : L"(null)");
}

} // namespace

void on_add_bridge_line(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item) {
	log_args(L"線を追加", edit, object, effect, item);
}

void on_remove_bridge_line(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item) {
	log_args(L"線を削除", edit, object, effect, item);
}

void on_apply_preset(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item) {
	log_args(L"適用", edit, object, effect, item);
}

} // namespace af2::buttons
