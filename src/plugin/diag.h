// S0の診断：SDKに書かれていない動き（docs/05_未確認事項.md）を実機のログで確かめる
// AF2_DIAG が1のときだけ、プロセスで最初の1回だけ動く
#pragma once
#include "sdk.h"

namespace af2 {
// InitializePlugin で受け取った本体のバージョン番号（main.cpp で定義）
extern DWORD g_host_version;
}

namespace af2::diag {

void run_once(FILTER_PROC_VIDEO* video);

// エフェクトごとに最初の1回だけ、オブジェクトの情報をログに出す
void log_object_once(FILTER_PROC_VIDEO* video, bool* logged_flag);

} // namespace af2::diag
