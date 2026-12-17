// GPUでの処理（SDKのシェーダー実行関数を使う）
#pragma once
#include "sdk.h"

namespace af2::gpu {

// "object" を上下左右に margin px ずつ広げ、元の絵を中央に置く
// 失敗したら false（オブジェクトは元のまま、または広がっただけで透明になる可能性がある）
bool pad_object(FILTER_PROC_VIDEO* video, int width, int height, int margin);

} // namespace af2::gpu
