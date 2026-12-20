#include "core/resample.h"

#include <algorithm>
#include <cmath>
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

ImageF resize_arrival(const ImageF& t, int width, int height, float factor, int threads) {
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
						if (v == kNever) continue;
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
