#include "margin.h"

#include <algorithm>
#include <cmath>

namespace af2 {

int compute_margin(const FillMargin* fills, int count, double edge_blur, bool is_filter_object) {
	if (is_filter_object || fills == nullptr || count <= 0) return 0;
	double widest = 0.0;
	for (int i = 0; i < count; i++) {
		const auto& f = fills[i];
		double m = std::max(f.grow, 0.0) + std::max(f.blur, 0.0) + std::max(f.displace, 0.0);
		widest = std::max(widest, m);
	}
	widest += std::max(edge_blur, 0.0);
	if (!(widest > 0.0)) return 0;	// NaN もここで0になる
	return static_cast<int>(std::min(std::ceil(widest), static_cast<double>(kMaxMargin)));
}

} // namespace af2
