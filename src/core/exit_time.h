// 退場（S16）：クリップの終わりに合わせて消えるときの時刻
#pragma once
#include <algorithm>

#include "core/progress_timeline.h"

namespace af2 {

// 通った順に消すときの時刻表。先端は、塗り・かたまり・オブジェクトごとに遅れて通る。
// どの先端も length 秒で通り抜け、いちばん遅い先端が end ちょうどに通り終わる
struct ExitPlan {
	double end = 0.0;		 // 全部消え終わる秒
	double length = 1.0;	 // 先端1つが通り抜ける秒
	double spread = 0.0;	 // 遅れの最大（秒）
	double squeeze = 1.0;	 // クリップに入りきらないとき、全部の長さに掛ける数
	double start(double delay) const { return end - (spread - delay + length) * squeeze; }
	// sec 秒の進み具合。0 = まだ、1 = 通り終わった。遅れの割り算の誤差で、最後が1に届かないことがないようにする
	double progress(double sec, double delay) const {
		if (sec >= end - (spread - delay) * squeeze - 1e-9) return 1.0;
		return std::clamp((sec - start(delay)) / std::max(length * squeeze, 1e-9), 0.0, 1.0);
	}
	double sec_at(double u, double delay) const { return start(delay) + u * length * squeeze; }
};

// clip：最後のフレームの秒（0より大きい）。tail：先端が通り終わってから、粒が消えるまでの秒
inline ExitPlan plan_exit(double clip, double length, double spread, double tail) {
	ExitPlan p;
	p.length = std::max(length, 1e-3);
	p.spread = std::max(spread, 0.0);
	const double total = p.length + p.spread + std::max(tail, 0.0);
	p.squeeze = total > clip ? std::max(clip, 0.0) / total : 1.0;
	p.end = clip - std::max(tail, 0.0) * p.squeeze;
	return p;
}

constexpr float kNoExit = -1e30f;  // まだ消え始めていない先端の t

// 進み具合 u の先端の t。from から始めて full で終わる（from は、見えている T の最小から、先端の前が光る・ぼける分を引いた値）。
// 始まる前は kNoExit、通り終わったら ProgressTimeline::kFull。ease：0〜1 を進行度に直す表
inline double exit_front(const ProgressTimeline& ease, double u, double from, double full) {
	if (!(u > 0.0)) return kNoExit;
	if (u >= 1.0) return ProgressTimeline::kFull;
	const double t = ease.t_at(u, full - from);
	return t >= ProgressTimeline::kFull ? t : t + from;
}
// 先端が t に届く進み具合（exit_front の逆）
inline double exit_reaching(const ProgressTimeline& ease, double t, double from, double full) { return ease.sec_reaching(t - from, full - from); }

} // namespace af2
