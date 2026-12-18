#include "core/distance.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace af2 {

namespace {

constexpr float kInf = 1e20f;

// 1次元の二乗距離変換（f は各点のコスト。0 = 印、kInf = 印なし）
void dt1d(const float* f, int n, float* d, std::vector<int>& v, std::vector<double>& z) {
	v.assign(static_cast<size_t>(n), 0);
	z.assign(static_cast<size_t>(n) + 1, 0.0);
	int k = 0;
	z[0] = -1e30;
	z[1] = 1e30;
	auto inter = [&](int q, int p) {
		return ((static_cast<double>(f[q]) + static_cast<double>(q) * q) - (static_cast<double>(f[p]) + static_cast<double>(p) * p)) /
			   (2.0 * q - 2.0 * p);
	};
	for (int q = 1; q < n; q++) {
		double s = inter(q, v[static_cast<size_t>(k)]);
		while (s <= z[static_cast<size_t>(k)]) {
			k--;
			s = inter(q, v[static_cast<size_t>(k)]);
		}
		k++;
		v[static_cast<size_t>(k)] = q;
		z[static_cast<size_t>(k)] = s;
		z[static_cast<size_t>(k) + 1] = 1e30;
	}
	k = 0;
	for (int q = 0; q < n; q++) {
		while (z[static_cast<size_t>(k) + 1] < q) k++;
		const int p = v[static_cast<size_t>(k)];
		d[q] = static_cast<float>(static_cast<double>(q - p) * (q - p) + f[p]);
	}
}

// 印（cost 0）からの距離。cost は w×h、kInf か 0
void edt(int w, int h, std::vector<float>& cost, ImageF& out) {
	std::vector<int> v;
	std::vector<double> z;
	const int n = std::max(w, h);
	std::vector<float> f(static_cast<size_t>(n)), d(static_cast<size_t>(n));
	// 列
	for (int x = 0; x < w; x++) {
		for (int y = 0; y < h; y++) f[static_cast<size_t>(y)] = cost[static_cast<size_t>(y) * w + x];
		dt1d(f.data(), h, d.data(), v, z);
		for (int y = 0; y < h; y++) cost[static_cast<size_t>(y) * w + x] = d[static_cast<size_t>(y)];
	}
	// 行
	out = ImageF(w, h);
	for (int y = 0; y < h; y++) {
		dt1d(&cost[static_cast<size_t>(y) * w], w, d.data(), v, z);
		for (int x = 0; x < w; x++) out.at(x, y) = std::sqrt(std::min(d[static_cast<size_t>(x)], kInf));
	}
}

} // namespace

void distance_to_outside(const Image<uint8_t>& inside, ImageF& out) {
	const int w = inside.width, h = inside.height;
	if (w <= 0 || h <= 0) {
		out = ImageF();
		return;
	}
	// 外側1pxを「外」として足した画像で測る（端からの距離も出るように）
	const int W = w + 2, H = h + 2;
	std::vector<float> cost(static_cast<size_t>(W) * H, 0.0f);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) cost[static_cast<size_t>(y + 1) * W + (x + 1)] = inside.at(x, y) ? kInf : 0.0f;
	ImageF big;
	edt(W, H, cost, big);
	out = ImageF(w, h);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) out.at(x, y) = inside.at(x, y) ? big.at(x + 1, y + 1) : 0.0f;
}

void distance_to_marked(const Image<uint8_t>& marked, ImageF& out) {
	const int w = marked.width, h = marked.height;
	bool any = false;
	std::vector<float> cost(static_cast<size_t>(w) * h);
	for (size_t i = 0; i < cost.size(); i++) {
		cost[i] = marked.pixels[i] ? 0.0f : kInf;
		any = any || marked.pixels[i];
	}
	if (!any) {
		out = ImageF(w, h, 0.0f);
		return;
	}
	edt(w, h, cost, out);
}

void blur(ImageF& img, double radius) {
	// 箱の半径 r を3回かけると、標準偏差はおよそ r。「ぼかし」の px をその2倍くらいの広がりと見なす
	const int r = static_cast<int>(std::lround(radius * 0.5));
	if (r <= 0 || img.empty()) return;
	const int w = img.width, h = img.height;
	std::vector<float> tmp(static_cast<size_t>(std::max(w, h)));
	auto pass = [&](float* data, int n, int stride) {
		// 端は端の値を延ばす
		double sum = 0.0;
		for (int i = -r; i <= r; i++) sum += data[static_cast<size_t>(std::clamp(i, 0, n - 1)) * stride];
		const double inv = 1.0 / (2 * r + 1);
		for (int i = 0; i < n; i++) {
			tmp[static_cast<size_t>(i)] = static_cast<float>(sum * inv);
			sum += data[static_cast<size_t>(std::clamp(i + r + 1, 0, n - 1)) * stride];
			sum -= data[static_cast<size_t>(std::clamp(i - r, 0, n - 1)) * stride];
		}
		for (int i = 0; i < n; i++) data[static_cast<size_t>(i) * stride] = tmp[static_cast<size_t>(i)];
	};
	for (int k = 0; k < 3; k++) {
		for (int y = 0; y < h; y++) pass(&img.pixels[static_cast<size_t>(y) * w], w, 1);
		for (int x = 0; x < w; x++) pass(&img.pixels[static_cast<size_t>(x)], h, w);
	}
}

} // namespace af2
