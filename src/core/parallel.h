// 行や列を分けて、いくつかのスレッドで動かす（S8）
#pragma once
#include <algorithm>
#include <thread>
#include <vector>

namespace af2 {

// [0, n) を threads 個に分けて fn(begin, end) を呼ぶ。threads ≦ 1 なら呼んだ所で1回だけ呼ぶ
template <typename F>
void parallel_for(int n, int threads, F&& fn) {
	threads = std::clamp(threads, 1, std::max(n, 1));
	if (threads <= 1 || n < 64) {
		fn(0, n);
		return;
	}
	std::vector<std::thread> pool;
	pool.reserve(static_cast<size_t>(threads - 1));
	const int step = (n + threads - 1) / threads;
	for (int k = 1; k < threads; k++) {
		const int b = k * step, e = std::min(n, b + step);
		if (b >= e) break;
		pool.emplace_back([&fn, b, e] { fn(b, e); });
	}
	fn(0, std::min(n, step));
	for (auto& t : pool) t.join();
}

// 使うスレッドの数の目安（論理コア数。わからなければ1）
inline int default_threads() {
	const unsigned c = std::thread::hardware_concurrency();
	return c == 0 ? 1 : static_cast<int>(std::min(c, 16u));
}

} // namespace af2
