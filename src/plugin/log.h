// ログ出力（AviUtl2のログウィンドウ・ログファイルへ）
#pragma once
#include "sdk.h"

namespace af2::log {

void set_handle(LOG_HANDLE* handle);

// printf形式（ワイド文字）。先頭に [プラグインの名前] を付け、1024文字までに切る（SDKの制限）
// verbose：動きや速さを詳しく追うための行
void info(const wchar_t* format, ...);
void verbose(const wchar_t* format, ...);
void warn(const wchar_t* format, ...);
void error(const wchar_t* format, ...);

} // namespace af2::log
