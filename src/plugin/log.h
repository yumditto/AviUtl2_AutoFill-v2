// ログ出力（AviUtl2のログウィンドウ・ログファイルへ）
#pragma once
#include "sdk.h"

namespace af2::log {

void set_handle(LOG_HANDLE* handle);

// printf形式（ワイド文字）。1024文字までに切る（SDKの制限）
void info(const wchar_t* format, ...);
void warn(const wchar_t* format, ...);
void error(const wchar_t* format, ...);

} // namespace af2::log
