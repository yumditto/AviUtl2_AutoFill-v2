// 1フレームの塗り（docs/01_構成案.md 2章の4〜7）
#pragma once
#include "sdk.h"

namespace af2::engine {

// "object"（余白を足した後）に塗りを描く。失敗したら false（絵は元のまま）
bool render(FILTER_PROC_VIDEO* video);

} // namespace af2::engine
