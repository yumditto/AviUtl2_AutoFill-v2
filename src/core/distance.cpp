#include "core/distance.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "core/parallel.h"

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
		const double d = (static_cast<double>(f[q]) + static_cast<double>(q) * q) - (static_cast<double>(f[p]) + static_cast<double>(p) * p);
		return q - p == 1 ? d * 0.5 : d / (2.0 * q - 2.0 * p);  // 隣どうしが多いので、割り算を省く（値は同じ）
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

// 列ごとに、いちばん近い印の行を求める（印が無い列は −1。上と下が同じ距離なら上）。
// 上から下、下から上へ1行ずつ見るだけで決まる。メモリを順に読むので、列ごとに解くより速い
template <typename Marked>
void nearest_row(int w, int h, Marked&& marked, std::vector<int32_t>& row, int threads) {
	row.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
	parallel_for(w, threads, [&](int x0, int x1) {
		for (int y = 0; y < h; y++) {
			int32_t* r = &row[static_cast<size_t>(y) * w];
			const int32_t* up = y > 0 ? r - w : nullptr;
			for (int x = x0; x < x1; x++) r[x] = marked(static_cast<size_t>(y) * w + x) ? y : (up ? up[x] : -1);
		}
		std::vector<int32_t> below(static_cast<size_t>(x1 - x0), -1);
		for (int y = h - 1; y >= 0; y--) {
			int32_t* r = &row[static_cast<size_t>(y) * w];
			for (int x = x0; x < x1; x++) {
				int32_t& b = below[static_cast<size_t>(x - x0)];
				if (r[x] == y) b = y;
				else if (b >= 0 && (r[x] < 0 || b - y < y - r[x])) r[x] = b;
			}
		}
	});
}

// 印（cost 0）からの距離。cost は w×h、kInf か 0。列・行ごとに分けて並列にできる
void edt(int w, int h, std::vector<float>& cost, ImageF& out, int threads) {
	// 列
	std::vector<int32_t> row;
	nearest_row(w, h, [&](size_t i) { return cost[i] == 0.0f; }, row, threads);
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = static_cast<size_t>(y) * w + x;
				const double d = row[i] - y;
				if (row[i] >= 0) cost[i] = static_cast<float>(d * d);
			}
		}
	});
	// 行
	out = ImageF(w, h);
	parallel_for(h, threads, [&](int y0, int y1) {
		std::vector<int> v;
		std::vector<double> z;
		std::vector<float> d(static_cast<size_t>(w));
		for (int y = y0; y < y1; y++) {
			dt1d(&cost[static_cast<size_t>(y) * w], w, d.data(), v, z);
			for (int x = 0; x < w; x++) out.at(x, y) = std::sqrt(std::min(d[static_cast<size_t>(x)], kInf));
		}
	});
}

} // namespace

void distance_to_outside(const Image<uint8_t>& inside, ImageF& out, int threads) {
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
	edt(W, H, cost, big, threads);
	out = ImageF(w, h);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) out.at(x, y) = inside.at(x, y) ? big.at(x + 1, y + 1) : 0.0f;
}

void distance_to_marked(const Image<uint8_t>& marked, ImageF& out, int threads) {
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
	edt(w, h, cost, out, threads);
}

namespace {

// 1次元：有限のコストの点だけで下側の包絡線を作り、各 q のいちばん近い点 p を返す（無ければ −1）
void nearest1d(const double* f, int n, int* out, std::vector<int>& v, std::vector<double>& z) {
	v.clear();
	z.clear();
	for (int q = 0; q < n; q++) {
		if (!(f[q] < 1e29)) continue;
		while (!v.empty()) {
			const int p = v.back();
			const double e = (f[q] + static_cast<double>(q) * q) - (f[p] + static_cast<double>(p) * p);
			const double s = q - p == 1 ? e * 0.5 : e / (2.0 * q - 2.0 * p);	// 隣どうしが多いので、割り算を省く（値は同じ）
			if (s <= z.back()) {
				v.pop_back();
				z.pop_back();
			} else {
				v.push_back(q);
				z.push_back(s);
				break;
			}
		}
		if (v.empty()) {
			v.push_back(q);
			z.push_back(-1e300);
		}
	}
	if (v.empty()) {
		for (int q = 0; q < n; q++) out[q] = -1;
		return;
	}
	size_t k = 0;
	for (int q = 0; q < n; q++) {
		while (k + 1 < v.size() && z[k + 1] < q) k++;
		out[q] = v[k];
	}
}

} // namespace

void nearest_marked(const Image<uint8_t>& marked, Image<int32_t>& nearest, int threads) {
	const int w = marked.width, h = marked.height;
	nearest = Image<int32_t>(w, h, -1);
	if (w <= 0 || h <= 0) return;
	// 列ごとに、いちばん近い印の行
	std::vector<int32_t> row;
	nearest_row(w, h, [&](size_t i) { return marked.pixels[i] != 0; }, row, threads);
	// 行ごとに、列の結果（縦の距離の二乗）をコストにして横に解く
	parallel_for(h, threads, [&](int y0, int y1) {
		std::vector<int> v;
		std::vector<double> z;
		std::vector<double> f(static_cast<size_t>(w));
		std::vector<int> idx(static_cast<size_t>(w));
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const int r = row[static_cast<size_t>(y) * w + x];
				f[static_cast<size_t>(x)] = r < 0 ? 1e30 : static_cast<double>(r - y) * (r - y);
			}
			nearest1d(f.data(), w, idx.data(), v, z);
			for (int x = 0; x < w; x++) {
				const int c = idx[static_cast<size_t>(x)];
				nearest.at(x, y) = c < 0 ? -1 : row[static_cast<size_t>(y) * w + c] * w + c;
			}
		}
	});
}

void shape_geometry(const ImageF& alpha, ImageF& dist, Image<int16_t>& dx, Image<int16_t>& dy, int threads) {
	const int w = alpha.width, h = alpha.height;
	Image<uint8_t> mask(w, h, 0);
	bool any = false;
	for (size_t i = 0; i < alpha.pixels.size(); i++) {
		mask.pixels[i] = alpha.pixels[i] >= 0.5f ? 1 : 0;
		any = any || mask.pixels[i];
	}
	dist = ImageF(w, h, kNoShape);
	dx = Image<int16_t>(w, h, 0);
	dy = Image<int16_t>(w, h, 0);
	if (!any) return;
	Image<int32_t> nearest;
	nearest_marked(mask, nearest, threads);
	ImageF inside;
	distance_to_outside(mask, inside, threads);
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = mask.index(x, y);
				if (mask.pixels[i]) {
					dist.pixels[i] = -inside.pixels[i];
					continue;
				}
				const int32_t k = nearest.pixels[i];
				const int nx = k % w, ny = k / w;
				const int ox = std::clamp(nx - x, -32767, 32767), oy = std::clamp(ny - y, -32767, 32767);
				dist.pixels[i] = std::sqrt(static_cast<float>(ox) * ox + static_cast<float>(oy) * oy);
				dx.pixels[i] = static_cast<int16_t>(ox);
				dy.pixels[i] = static_cast<int16_t>(oy);
			}
		}
	});
}

void smooth_edge_offset(const ImageF& alpha, ImageF& soft, int threads) {
	const int w = alpha.width, h = alpha.height;
	soft = ImageF(w, h, 0.0f);
	Image<uint8_t> outside(w, h, 0);
	for (size_t i = 0; i < alpha.pixels.size(); i++) outside.pixels[i] = alpha.pixels[i] >= 0.5f ? 0 : 1;
	Image<int32_t> nearest;
	nearest_marked(outside, nearest, threads);
	auto sample = [&](double x, double y) {
		const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
		const double fx = x - x0, fy = y - y0;
		auto at = [&](int px, int py) { return static_cast<double>(alpha.at(std::clamp(px, 0, w - 1), std::clamp(py, 0, h - 1))); };
		return (at(x0, y0) * (1.0 - fx) + at(x0 + 1, y0) * fx) * (1.0 - fy) + (at(x0, y0 + 1) * (1.0 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
	};
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = alpha.index(x, y);
				const int32_t k = nearest.pixels[i];
				if (outside.pixels[i] || k < 0) continue;
				const int ox = k % w, oy = k / w;
				const double dx = x - ox, dy = y - oy, d = std::sqrt(dx * dx + dy * dy);
				// 画像の端の方が近ければ、端が縁になる（補正しない）
				if (std::min({ x, y, w - 1 - x, h - 1 - y }) + 1 < d) continue;
				// 縁の位置 = 外のピクセルと、その1つ内側の A の合計から
				const double a = std::clamp(static_cast<double>(alpha.pixels[static_cast<size_t>(k)]), 0.0, 1.0);
				const double b = std::clamp(sample(ox + dx / d, oy + dy / d), 0.0, 1.0);
				soft.pixels[i] = static_cast<float>(std::clamp(a + b - 1.5, -1.0, 0.0));
			}
		}
	});
}

void blur(ImageF& img, double radius, int threads) {
	// 箱の半径 r を3回かけると、標準偏差はおよそ r。「ぼかし」の px をその2倍くらいの広がりと見なす
	const int r = static_cast<int>(std::lround(radius * 0.5));
	if (r <= 0 || img.empty()) return;
	const int w = img.width, h = img.height;
	auto pass = [r](float* data, int n, size_t stride, std::vector<float>& tmp) {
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
		parallel_for(h, threads, [&](int y0, int y1) {
			std::vector<float> tmp(static_cast<size_t>(w));
			for (int y = y0; y < y1; y++) pass(&img.pixels[static_cast<size_t>(y) * w], w, 1, tmp);
		});
		parallel_for(w, threads, [&](int x0, int x1) {
			std::vector<float> tmp(static_cast<size_t>(h));
			for (int x = x0; x < x1; x++) pass(&img.pixels[static_cast<size_t>(x)], h, static_cast<size_t>(w), tmp);
		});
	}
}

} // namespace af2
