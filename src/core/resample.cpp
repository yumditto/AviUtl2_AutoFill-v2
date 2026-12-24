#include "core/resample.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>
#include <vector>

#include "core/fmm.h"
#include "core/parallel.h"

namespace af2 {

namespace {

// 1つの軸の重み：出力 i が読む入力の範囲と重み
struct Tap {
	int index;
	float weight;
};

std::vector<std::vector<Tap>> make_taps(int n_in, int n_out) {
	std::vector<std::vector<Tap>> taps(static_cast<size_t>(n_out));
	const double ratio = static_cast<double>(n_in) / n_out;
	for (int i = 0; i < n_out; i++) {
		auto& t = taps[static_cast<size_t>(i)];
		if (ratio > 1.0) {
			// 縮小：[i×ratio, (i+1)×ratio) を面積で平均
			const double a = i * ratio, b = (i + 1) * ratio;
			for (int k = static_cast<int>(std::floor(a)); k < static_cast<int>(std::ceil(b)); k++) {
				const double w = std::min<double>(b, k + 1) - std::max<double>(a, k);
				if (w > 1e-9) t.push_back(Tap{ std::clamp(k, 0, n_in - 1), static_cast<float>(w / ratio) });
			}
		} else {
			// 拡大：中心どうしで直線補間（端は端の値）
			const double u = (i + 0.5) * ratio - 0.5;
			const int k0 = static_cast<int>(std::floor(u));
			const float f = static_cast<float>(u - k0);
			t.push_back(Tap{ std::clamp(k0, 0, n_in - 1), 1.0f - f });
			if (f > 0.0f) t.push_back(Tap{ std::clamp(k0 + 1, 0, n_in - 1), f });
		}
	}
	return taps;
}

} // namespace

ImageF resize_image(const ImageF& src, int width, int height, int threads) {
	if (src.empty() || width <= 0 || height <= 0) return ImageF();
	if (src.width == width && src.height == height) return src;
	const auto tx = make_taps(src.width, width), ty = make_taps(src.height, height);
	ImageF tmp(width, src.height), out(width, height);
	parallel_for(src.height, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++)
			for (int x = 0; x < width; x++) {
				float v = 0.0f;
				for (const Tap& t : tx[static_cast<size_t>(x)]) v += src.at(t.index, y) * t.weight;
				tmp.at(x, y) = v;
			}
	});
	parallel_for(height, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++)
			for (int x = 0; x < width; x++) {
				float v = 0.0f;
				for (const Tap& t : ty[static_cast<size_t>(y)]) v += tmp.at(x, t.index) * t.weight;
				out.at(x, y) = v;
			}
	});
	return out;
}

void keep_specks(const ImageF& from, ImageF& to, int threads) {
	if (from.empty() || to.empty()) return;
	const double rx = static_cast<double>(to.width) / from.width, ry = static_cast<double>(to.height) / from.height;
	// 元のピクセル i が重なる、直した後のピクセルの範囲
	auto range = [](int i, double r, int size) {
		const int a = std::min(static_cast<int>(std::floor(i * r + 1e-6)), size - 1);
		return std::pair<int, int>(a, std::clamp(static_cast<int>(std::ceil((i + 1) * r - 1e-6)) - 1, a, size - 1));
	};
	std::vector<std::pair<size_t, float>> lost;
	std::mutex mutex;
	parallel_for(from.height, threads, [&](int row0, int row1) {
		std::vector<std::pair<size_t, float>> mine;
		for (int y = row0; y < row1; y++) {
			const auto [y0, y1] = range(y, ry, to.height);
			for (int x = 0; x < from.width; x++) {
				const float a = from.at(x, y);
				if (a < 0.5f) continue;
				const auto [x0, x1] = range(x, rx, to.width);
				if (to.at(x0, y0) >= 0.5f) continue;
				// 上下左右の隣に形が残っていれば、塗りはそこから入れる
				bool found = false;
				for (int j = std::max(y0 - 1, 0); j <= std::min(y1 + 1, to.height - 1) && !found; j++)
					for (int i = std::max(x0 - 1, 0); i <= std::min(x1 + 1, to.width - 1) && !found; i++)
						found = to.at(i, j) >= 0.5f && ((i >= x0 && i <= x1) || (j >= y0 && j <= y1));
				if (found) continue;
				for (int j = y0; j <= y1; j++)
					for (int i = x0; i <= x1; i++) mine.emplace_back(to.index(i, j), a);
			}
		}
		std::lock_guard<std::mutex> lock(mutex);
		lost.insert(lost.end(), mine.begin(), mine.end());
	});
	for (const auto& [i, a] : lost) to.pixels[i] = std::max(to.pixels[i], a);
}

ImageF resize_arrival(const ImageF& t, int width, int height, float factor, int threads, const Image<int32_t>* from, const Image<int32_t>* to) {
	if (t.empty() || width <= 0 || height <= 0) return ImageF();
	const auto tx = make_taps(t.width, width), ty = make_taps(t.height, height);
	ImageF out(width, height, kNever);
	parallel_for(height, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < width; x++) {
				double sum = 0.0, wsum = 0.0;
				for (const Tap& a : ty[static_cast<size_t>(y)])
					for (const Tap& b : tx[static_cast<size_t>(x)]) {
						const float v = t.at(b.index, a.index);
						if (v == kNever || (from && to && from->at(b.index, a.index) != to->at(x, y))) continue;
						const double w = static_cast<double>(a.weight) * b.weight;
						sum += v * w;
						wsum += w;
					}
				if (wsum > 1e-9) out.at(x, y) = static_cast<float>(sum / wsum * factor);
			}
		}
	});
	return out;
}

} // namespace af2
