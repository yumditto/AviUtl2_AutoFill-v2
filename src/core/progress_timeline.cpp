#include "core/progress_timeline.h"

#include <algorithm>
#include <cmath>

namespace af2 {

void ProgressTimeline::build(std::vector<double> progress, double fps) {
	progress_ = std::move(progress);
	fps_ = fps > 1e-6 ? fps : 30.0;
	running_max_.resize(progress_.size());
	double m = -1e300, lo = 1e300, hi = -1e300;
	for (size_t i = 0; i < progress_.size(); i++) {
		m = std::max(m, progress_[i]);
		running_max_[i] = m;
		lo = std::min(lo, progress_[i]);
		hi = std::max(hi, progress_[i]);
	}
	animated_ = !progress_.empty() && hi - lo > 1e-6;
}

double ProgressTimeline::progress_at(double sec) const {
	if (progress_.empty() || sec < 0.0) return 0.0;
	const double f = sec * fps_;
	const size_t n = progress_.size();
	const double f0 = std::floor(f);
	if (f0 >= static_cast<double>(n - 1)) return progress_.back();
	const size_t i = static_cast<size_t>(f0);
	const double w = f - f0;
	return progress_[i] + (progress_[i + 1] - progress_[i]) * w;
}

double ProgressTimeline::t_at(double sec, double t_max) const {
	const double p = progress_at(sec);
	if (p >= 100.0) return kFull;
	return std::clamp(p, 0.0, 100.0) / 100.0 * t_max;
}

double ProgressTimeline::sec_reaching(double t, double t_max) const {
	if (running_max_.empty()) return 0.0;
	const double p = t_max > 0.0 ? t / t_max * 100.0 : 0.0;
	auto it = std::lower_bound(running_max_.begin(), running_max_.end(), p);
	if (it == running_max_.end()) return static_cast<double>(running_max_.size() - 1) / fps_;
	const size_t i = static_cast<size_t>(it - running_max_.begin());
	if (i == 0) return 0.0;
	const double a = running_max_[i - 1], b = running_max_[i];
	const double w = b > a ? (p - a) / (b - a) : 1.0;
	return (static_cast<double>(i - 1) + std::clamp(w, 0.0, 1.0)) / fps_;
}

} // namespace af2
