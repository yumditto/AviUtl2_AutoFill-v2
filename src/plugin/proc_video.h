#pragma once
#include "sdk.h"

namespace af2 {

// InitializePlugin で受け取った本体のバージョン番号（main.cpp で定義）
extern DWORD g_host_version;

bool proc_video(FILTER_PROC_VIDEO* video);

} // namespace af2
