#include "core/char_order.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace af2 {

namespace {
uint64_t splitmix(uint64_t& s) {
	uint64_t z = (s += 0x9E3779B97F4A7C15ull);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}
} // namespace

double char_rank(int index, int num, CharOrder order, uint32_t seed) {
	if (num <= 1) return 0.0;
	index = std::clamp(index, 0, num - 1);
	const double c = (num - 1) * 0.5;
	const double d = std::abs(index - c);
	const double d_min = (num % 2 == 0) ? 0.5 : 0.0;
	switch (order) {
	case CharOrder::Backward: return static_cast<double>(num - 1 - index);
	case CharOrder::FromCenter: return d - d_min;
	case CharOrder::FromOutside: return c - d;
	case CharOrder::Random: {
		// Fisher–Yates。文字数は多くても数百なので毎回作る
		std::vector<int> perm(static_cast<size_t>(num));
		std::iota(perm.begin(), perm.end(), 0);
		uint64_t s = (static_cast<uint64_t>(seed) << 32) ^ static_cast<uint64_t>(num) ^ 0x5A17ull;
		for (int i = num - 1; i > 0; i--) {
			const int j = static_cast<int>(splitmix(s) % static_cast<uint64_t>(i + 1));
			std::swap(perm[static_cast<size_t>(i)], perm[static_cast<size_t>(j)]);
		}
		return static_cast<double>(perm[static_cast<size_t>(index)]);
	}
	default: return static_cast<double>(index);
	}
}

double char_rank_last(int num, CharOrder order) {
	if (num <= 1) return 0.0;
	if (order == CharOrder::FromCenter || order == CharOrder::FromOutside) return static_cast<double>((num - 1) / 2);
	return static_cast<double>(num - 1);
}

} // namespace af2
