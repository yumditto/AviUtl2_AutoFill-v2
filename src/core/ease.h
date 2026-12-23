// 進め方「時間」（S12）：かかる時間とイージングから、秒 → 進行度（%）を作る
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace af2 {

// ui::EaseMode と同じ番号
enum class Ease { Linear = 0, In = 1, Out = 2, InOut = 3 };

// u：0〜1。power：曲がり方（1 = 直線、大きいほど強い）
inline double ease(double u, Ease mode, double power) {
	u = std::clamp(u, 0.0, 1.0);
	const double p = std::max(power, 1.0);
	switch (mode) {
	case Ease::In: return std::pow(u, p);
	case Ease::Out: return 1.0 - std::pow(1.0 - u, p);
	case Ease::InOut: return u < 0.5 ? 0.5 * std::pow(2.0 * u, p) : 1.0 - 0.5 * std::pow(2.0 - 2.0 * u, p);
	default: return u;
	}
}

// 0 〜 duration 秒の進行度（0〜100）を n + 1 個の点にした表。1秒あたり n / duration 個（ProgressTimeline の fps に渡す）
constexpr int kEaseSamples = 1024;
inline std::vector<double> ease_progress(Ease mode, double power, int n = kEaseSamples) {
	std::vector<double> v(static_cast<size_t>(n) + 1);
	for (int i = 0; i <= n; i++) v[static_cast<size_t>(i)] = 100.0 * ease(static_cast<double>(i) / n, mode, power);
	v.back() = 100.0;
	return v;
}

} // namespace af2
