// 設定欄のボタン
#pragma once
#include "sdk.h"

namespace af2::buttons {

// 線ブリッジ：線データを読み、1本足す・最後の1本を消す
void on_add_bridge_line(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);
void on_remove_bridge_line(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);

// 「初期値に戻す」ボタン。index は ui::reset_group の番号（ボタンごとに別の関数にする）
using ButtonCallback = void (*)(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);
ButtonCallback reset_callback(int index);

// 「重ねる順::動かす塗り」で選んだ塗りを、1つ上・1つ下に重ねる（S15）。「順序」を1から振り直す
void on_fill_up(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);
void on_fill_down(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);

// プリセットの適用（S7で実装。S0ではログだけ）
void on_apply_preset(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);

} // namespace af2::buttons
