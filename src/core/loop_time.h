// ループ再生の時刻（S10）。ui::LoopMode と同じ番号：0 = なし、1 = 繰り返し、2 = 往復
#pragma once
#include <algorithm>
#include <cmath>

namespace af2 {

// sec（秒）を period ごとに繰り返す。往復は 0 → period → 0 と行って戻る。始まる前（0以下）はそのまま
inline double loop_time(double sec, int mode, double period) {
	if (mode == 0 || sec <= 0.0) return sec;
	const double p = std::max(period, 1e-3);
	if (mode == 1) return std::fmod(sec, p);
	const double m = std::fmod(sec, 2.0 * p);
	return m <= p ? m : 2.0 * p - m;
}

} // namespace af2
