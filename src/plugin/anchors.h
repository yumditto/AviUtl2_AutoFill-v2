// プレビュー上のアンカー（始点、のちに線ブリッジ）
#pragma once
#include "sdk.h"

namespace af2::anchors {

// 始点のアンカーを置く：点1〜5（半径の円つき）、またはノイズ始点の位置
void set_point_anchors(FILTER_PROC_VIDEO* video);

} // namespace af2::anchors
