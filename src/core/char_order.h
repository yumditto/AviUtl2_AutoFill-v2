// オブジェクト毎の遅延の順番（S9）。個別オブジェクトの番号 → 何番目に出るか（遅延 = 順位 × オブジェクト毎の遅延）
#pragma once
#include <cstdint>

namespace af2 {

// ui::CharOrder と同じ番号
enum class CharOrder { Forward = 0, Backward = 1, Random = 2, FromCenter = 3, FromOutside = 4 };

// index：0〜num−1。戻り値は 0 以上（中央から・外側からは同じ距離の文字が同じ順位。偶数の数でも 0 から始まる）
// ランダムは seed で決まる並べ替え（同じ seed・数なら毎回同じ）
double char_rank(int index, int num, CharOrder order, uint32_t seed);
// いちばん後の順位
double char_rank_last(int num, CharOrder order);

} // namespace af2
