// 行や列を分けて、いくつかのスレッドで動かす（S8）
#pragma once
#include <algorithm>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace af2 {

// [0, n) を threads 個に分けて fn(begin, end) を呼ぶ。threads ≦ 1 なら呼んだ所で1回だけ呼ぶ
// スレッドを作れなかった分は呼んだ所で動かす。fn の例外は全部のスレッドを待ってから投げ直す
// （スレッドの中から例外が出たり、join せずに壊したりすると、プロセスごと落ちるため）
template <typename F>
void parallel_for(int n, int threads, F&& fn) {
	threads = std::clamp(threads, 1, std::max(n, 1));
	if (threads <= 1 || n < 64) {
		fn(0, n);
		return;
	}
	std::exception_ptr error;
	std::mutex error_mutex;
	auto guarded = [&](int b, int e) {
		try {
			fn(b, e);
		} catch (...) {
			std::lock_guard<std::mutex> lock(error_mutex);
			if (!error) error = std::current_exception();
		}
	};
	std::vector<std::thread> pool;
	const int step = (n + threads - 1) / threads;
	try {
		pool.reserve(static_cast<size_t>(threads - 1));
	} catch (...) {
	}
	for (int k = 1; k < threads; k++) {
		const int b = k * step, e = std::min(n, b + step);
		if (b >= e) break;
		bool started = false;
		try {
			pool.emplace_back(guarded, b, e);
			started = true;
		} catch (...) {
		}
		if (!started) guarded(b, e);
	}
	guarded(0, std::min(n, step));
	for (auto& t : pool) t.join();
	if (error) std::rethrow_exception(error);
}

// 使うスレッドの数の目安（論理コア数。わからなければ1）
inline int default_threads() {
	const unsigned c = std::thread::hardware_concurrency();
	return c == 0 ? 1 : static_cast<int>(std::min(c, 16u));
}

// 画像の大きさに合わせたスレッドの数。小さい画像（個別オブジェクトの1文字など）はスレッドを作る時間の方が長いので1つ
inline int threads_for_pixels(long long pixels) {
	constexpr long long kSmall = 256 * 1024;  // これより少なければ並列にしない
	if (pixels < kSmall) return 1;
	return std::min(default_threads(), static_cast<int>(std::max(2LL, pixels / kSmall)));
}

} // namespace af2
