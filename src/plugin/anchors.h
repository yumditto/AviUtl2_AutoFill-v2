// プレビュー上のアンカー（始点、のちに線ブリッジ）
#pragma once
#include "sdk.h"

namespace af2::anchors {

// 始点の点を置く。S0は点1だけ
void set_point_anchors(FILTER_PROC_VIDEO* video);

} // namespace af2::anchors
