#include "core/speed_table.h"

#include <algorithm>
#include <cmath>

namespace af2 {

void SpeedTable::build(const std::vector<double>& speeds, double fps, double exposure) {
	fps_ = fps > 0.0 ? fps : 30.0;
	t_.assign(std::max<size_t>(speeds.size(), 1), 0.0);
	if (speeds.empty()) {
		first_rate_ = last_rate_ = 0.0;
		return;
	}
	auto v = [&](size_t i) { return std::max(speeds[i], 0.0) * exposure / fps_; };
	for (size_t i = 1; i < speeds.size(); i++) t_[i] = t_[i - 1] + 0.5 * (v(i - 1) + v(i));
	first_rate_ = v(0);
	last_rate_ = v(speeds.size() - 1);
}

void SpeedTable::build_constant(double speed, double fps, double exposure, int frames) {
	build(std::vector<double>(static_cast<size_t>(std::max(frames, 1)), speed), fps, exposure);
}

double SpeedTable::t_at_frame(double frame) const {
	if (t_.empty()) return 0.0;
	if (frame <= 0.0) return frame * first_rate_;
	const double last = static_cast<double>(t_.size() - 1);
	if (frame >= last) return t_.back() + (frame - last) * last_rate_;
	const size_t i = static_cast<size_t>(frame);
	const double f = frame - static_cast<double>(i);
	return t_[i] + (t_[i + 1] - t_[i]) * f;
}

double SpeedTable::sec_at_t(double t) const {
	if (t_.empty() || t <= 0.0) return 0.0;
	if (t > t_.back()) {
		if (last_rate_ <= 0.0) return static_cast<double>(t_.size() - 1) / fps_;
		return (static_cast<double>(t_.size() - 1) + (t - t_.back()) / last_rate_) / fps_;
	}
	// t_ は増えるだけなので二分探索。最初に t 以上になる所
	const auto it = std::lower_bound(t_.begin(), t_.end(), t);
	const size_t i = static_cast<size_t>(it - t_.begin());
	if (i == 0) return 0.0;
	const double a = t_[i - 1], b = t_[i];
	const double f = b > a ? (t - a) / (b - a) : 0.0;
	return (static_cast<double>(i - 1) + f) / fps_;
}

} // namespace af2
