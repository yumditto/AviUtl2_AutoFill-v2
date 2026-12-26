#include "core/seed_trail.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include "core/distance.h"
#include "core/fmm.h"
#include "core/noise.h"
#include "core/parallel.h"

namespace af2 {

namespace {

// 時刻の表。at(p, k) = かたまり p の、k 番目の時刻（計算解像度の px）。戻る時刻は、いちばん進んだ時刻のままにする
struct TimeTable {
	size_t count = 0;
	std::vector<double> value;
	template <typename Frame>
	TimeTable(const std::vector<Frame>& frames, const std::vector<double>& full, double scale) : count(frames.size()) {
		for (size_t p = 0; p < std::max<size_t>(full.size(), 1); p++) {
			double last = 0.0;
			for (const Frame& f : frames) {
				last = std::max(last, (f.at.t + f.at.u * (full.empty() ? 0.0 : full[p])) * scale);
				value.push_back(last);
			}
		}
	}
	const double* row(size_t part) const { return &value[std::min(part, value.size() / count - 1) * count]; }
};

size_t part_at(const Image<int32_t>* part, size_t i) { return part ? static_cast<size_t>(std::max(part->pixels[i], 0)) : 0; }

// 秒 → t（計算解像度の px）を表にした物。ピクセルごとに何十回も引くので、間は直線でつなぐ
struct DelayTable {
	std::vector<float> t;
	double per_sec = 0.0;
	DelayTable(const std::function<double(double)>& sec_to_t, double longest, double scale) {
		constexpr int kN = 4096;
		longest = std::max(longest, 1e-6);
		per_sec = kN / longest;
		for (int i = 0; i <= kN; i++) t.push_back(static_cast<float>(sec_to_t(i / per_sec) * scale));
	}
	double at(double sec) const {
		const double x = std::clamp(sec * per_sec, 0.0, static_cast<double>(t.size() - 1));
		const size_t i = std::min(static_cast<size_t>(x), t.size() - 2);
		return t[i] + (t[i + 1] - t[i]) * (x - static_cast<double>(i));
	}
};

// 「時刻 ≧ 待つ時間」に初めてなる時刻。待つ時間 wait(k) は k 番目の時刻の値で、間は直線でつなぐ。最後の後は最後の値のまま
template <typename Wait>
float first_time(const double* time, size_t count, Wait&& wait) {
	double before = time[0] - wait(0);
	if (before >= 0.0) return static_cast<float>(time[0]);
	double last = 0.0;
	for (size_t k = 1; k < count; k++) {
		last = wait(k);
		const double now = time[k] - last;
		if (now >= 0.0) return static_cast<float>(time[k - 1] + (time[k] - time[k - 1]) * (-before) / (now - before));
		before = now;
	}
	return static_cast<float>(count > 1 ? last : wait(0));
}

} // namespace

SeedTrail noise_trail(const ImageF& alpha, const std::vector<SeedFrame>& frames, double scale, const std::function<double(double)>& sec_to_t,
					  const Image<int32_t>* part, int threads) {
	const int w = alpha.width, h = alpha.height;
	struct State {
		int step = 1, grid_w = 0;
		std::vector<ImageF> maps;
		std::vector<float> top;
	};
	auto state = std::make_shared<State>();
	// 模様は粗い格子で持つ（いちばん細かい模様の1/4まで。全部で約200MBまで）
	double finest = 1e9, longest = 0.0;
	for (const SeedFrame& f : frames) {
		finest = std::min(finest, std::max(f.noise.scale * scale, 1.0) / std::exp2(std::clamp(f.noise.complexity, 1, 10) - 1));
		longest = std::max(longest, f.noise.duration);
	}
	double step = std::clamp(std::floor(finest * 0.25), 1.0, 32.0);
	step = std::max(step, std::ceil(std::sqrt(static_cast<double>(w) * h * static_cast<double>(frames.size()) / 50e6)));
	state->step = static_cast<int>(step);
	state->grid_w = static_cast<int>(std::ceil(w / step)) + 2;
	const int grid_h = static_cast<int>(std::ceil(h / step)) + 2;
	auto read = [state](const ImageF& map, int x, int y) {
		const float gx = (static_cast<float>(x) + 0.5f) / static_cast<float>(state->step), gy = (static_cast<float>(y) + 0.5f) / static_cast<float>(state->step);
		const int ix = static_cast<int>(gx), iy = static_cast<int>(gy);
		const float fx = gx - static_cast<float>(ix), fy = gy - static_cast<float>(iy);
		const float *a = &map.pixels[map.index(ix, iy)], *b = a + state->grid_w;
		const float top = a[0] + (a[1] - a[0]) * fx, bottom = b[0] + (b[1] - b[0]) * fx;
		return top + (bottom - top) * fy;
	};
	for (const SeedFrame& f : frames) {
		const FractalNoise noise(f.noise.seed);
		const double inv = 1.0 / std::max(f.noise.scale * scale, 1e-3), z = f.noise.evolution / 360.0;
		ImageF map(state->grid_w, grid_h);
		parallel_for(grid_h, threads, [&](int y0, int y1) {
			for (int y = y0; y < y1; y++)
				for (int x = 0; x < state->grid_w; x++)
					map.at(x, y) = static_cast<float>(noise.value01((x * step - w * 0.5 - f.noise.offset_x * scale) * inv, (y * step - h * 0.5 - f.noise.offset_y * scale) * inv, z,
																	f.noise.complexity, f.noise.contrast));
		});
		float top = 0.0f;
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				if (alpha.at(x, y) >= 0.5f) top = std::max(top, read(map, x, y));
		state->maps.push_back(std::move(map));
		state->top.push_back(top);
	}
	SeedTrail out;
	out.strength = ImageF(w, h, 0.0f);
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++)
			for (int x = 0; x < w; x++)
				for (const ImageF& map : state->maps) out.strength.at(x, y) = std::max(out.strength.at(x, y), read(map, x, y));
	});
	const DelayTable delay(sec_to_t, longest, scale);
	out.solve = [=](const std::vector<double>& full, ImageF& initial) {
		const TimeTable time(frames, full, scale);
		initial = ImageF(w, h, kNever);
		parallel_for(h, threads, [&](int y0, int y1) {
			for (int y = y0; y < y1; y++)
				for (int x = 0; x < w; x++) {
					const size_t i = initial.index(x, y);
					initial.pixels[i] = first_time(time.row(part_at(part, i)), time.count, [&](size_t k) {
						return delay.at(std::max(state->top[k] - read(state->maps[k], x, y), 0.0f) * frames[k].noise.duration);
					});
				}
		});
	};
	return out;
}

SeedTrail value_trail(const ImageF& value, const ImageF& alpha, bool invert, const std::vector<SeedFrame>& frames, double scale,
					  const std::function<double(double)>& sec_to_t, const Image<int32_t>* part, int threads) {
	auto level = [invert](float v, double contrast) {
		const double x = std::clamp(static_cast<double>(v), 0.0, 1.0);
		return std::clamp(((invert ? 1.0 - x : x) - 0.5) * std::max(contrast, 0.0) / 100.0 + 0.5, 0.0, 1.0);
	};
	std::vector<double> top;
	double longest = 0.0;
	for (const SeedFrame& f : frames) {
		double m = 0.0;
		for (size_t i = 0; i < value.pixels.size(); i++)
			if (alpha.pixels[i] >= 0.5f) m = std::max(m, level(value.pixels[i], f.value_contrast));
		top.push_back(m);
		longest = std::max(longest, f.value_duration);
	}
	SeedTrail out;
	out.strength = ImageF(value.width, value.height, 0.0f);
	for (size_t i = 0; i < value.pixels.size(); i++)
		if (alpha.pixels[i] >= 0.5f)
			for (const SeedFrame& f : frames) out.strength.pixels[i] = std::max(out.strength.pixels[i], static_cast<float>(level(value.pixels[i], f.value_contrast)));
	const DelayTable delay(sec_to_t, longest, scale);
	out.solve = [=, &value, &alpha](const std::vector<double>& full, ImageF& initial) {
		const TimeTable time(frames, full, scale);
		initial = ImageF(value.width, value.height, kNever);
		parallel_for(value.height, threads, [&](int y0, int y1) {
			for (size_t i = initial.index(0, y0); i < initial.index(0, y1); i++) {
				if (alpha.pixels[i] < 0.5f) continue;
				initial.pixels[i] = first_time(time.row(part_at(part, i)), time.count, [&](size_t k) {
					return delay.at(std::max(top[k] - level(value.pixels[i], frames[k].value_contrast), 0.0) * frames[k].value_duration);
				});
			}
		});
	};
	return out;
}

SeedTrail edge_trail(const ImageF& alpha, const std::vector<SeedFrame>& frames, double scale, const Image<int32_t>* part, bool fence) {
	const int w = alpha.width, h = alpha.height;
	struct State {
		Image<int32_t> label;
		std::vector<std::vector<int>> rim;	// かたまりごとの、縁のピクセル（線が最初に触れるのは、いつも縁）
		std::vector<size_t> part;
	};
	auto state = std::make_shared<State>();
	int count = 0;
	label_shapes(alpha, fence ? part : nullptr, state->label, count);
	state->rim.resize(static_cast<size_t>(count));
	state->part.resize(static_cast<size_t>(count));
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const int id = state->label.at(x, y);
			if (id < 0) continue;
			auto same = [&](int nx, int ny) { return alpha.inside(nx, ny) && state->label.at(nx, ny) == id; };
			if (same(x - 1, y) && same(x + 1, y) && same(x, y - 1) && same(x, y + 1)) continue;
			state->rim[static_cast<size_t>(id)].push_back(y * w + x);
			state->part[static_cast<size_t>(id)] = part_at(part, alpha.index(x, y));
		}
	SeedTrail out;
	out.solve = [=](const std::vector<double>& full, ImageF& initial) {
		initial = ImageF(w, h, kNever);
		if (state->rim.empty()) return;
		const TimeTable time(frames, full, scale);
		struct Way {
			double x, y;
			double along(int i, int width) const { return (i % width + 0.5) * x + (i / width + 0.5) * y; }
		};
		auto way_of = [](double degree) { return Way{ std::cos(degree * 3.14159265358979323846 / 180.0), std::sin(degree * 3.14159265358979323846 / 180.0) }; };
		auto nearest = [&](const std::vector<int>& rim, const Way& way) {
			double m = 1e30;
			for (int i : rim) m = std::min(m, way.along(i, w));
			return m;
		};
		// 時刻ごとに、線がかたまりに触れるまでの距離
		const size_t shapes = state->rim.size(), steps = frames.size();
		std::vector<double> wait(shapes * steps);
		for (size_t k = 0; k < steps; k++) {
			const Way way = way_of(frames[k].edge_angle);
			double g = 1e30;
			for (size_t s = 0; s < shapes; s++) g = std::min(g, wait[s * steps + k] = nearest(state->rim[s], way));
			for (size_t s = 0; s < shapes; s++) wait[s * steps + k] = part ? 0.0 : wait[s * steps + k] - g;
		}
		for (size_t s = 0; s < shapes; s++) {
			const double* at = time.row(state->part[s]);
			const double t0 = first_time(at, steps, [&](size_t k) { return wait[s * steps + k]; });
			// その時の線の向き
			size_t k = 1;
			while (k < steps && at[k] < t0) k++;
			double angle = frames.back().edge_angle;
			if (k < steps) {
				const double span = at[k] - at[k - 1], x = span > 0.0 ? std::clamp((t0 - at[k - 1]) / span, 0.0, 1.0) : 0.0;
				angle = frames[k - 1].edge_angle + (frames[k].edge_angle - frames[k - 1].edge_angle) * x;
			}
			const Way way = way_of(angle);
			const double m = nearest(state->rim[s], way);
			for (int i : state->rim[s]) {
				const double d = way.along(i, w) - m;
				if (d <= 1.0) initial.pixels[static_cast<size_t>(i)] = static_cast<float>(t0 + d);
			}
		}
	};
	// 始点の強さ：線が最初に触れた所
	ImageF initial;
	out.solve(std::vector<double>(1, 1.0), initial);
	out.strength = ImageF(w, h, 0.0f);
	for (size_t i = 0; i < initial.pixels.size(); i++)
		if (initial.pixels[i] != kNever) out.strength.pixels[i] = 1.0f;
	return out;
}

SeedTrail layer_trail(int width, int height, const ImageF& value, const std::vector<PoseFrame>& frames, double scale, const Image<int32_t>* part,
					  int threads) {
	// ピクセルごとに、最初に触れた時刻を (t, u) で持つ。100%の t が変わっても、置き直さなくてよい
	auto t_of = std::make_shared<ImageF>(width, height, kNever), u_of = std::make_shared<ImageF>(width, height, 0.0f);
	SeedTrail out;
	out.strength = ImageF(width, height, 0.0f);
	out.solve = [=](const std::vector<double>& full, ImageF& initial) {
		initial = ImageF(width, height, kNever);
		for (size_t i = 0; i < initial.pixels.size(); i++) {
			if (t_of->pixels[i] == kNever) continue;
			const size_t p = part_at(part, i);
			initial.pixels[i] = static_cast<float>((t_of->pixels[i] + u_of->pixels[i] * (full.empty() ? 0.0 : full[std::min(p, full.size() - 1)])) * scale);
		}
	};
	// 相手の形（0.5 以上）と、その外接する四角
	int x0 = value.width, y0 = value.height, x1 = -1, y1 = -1;
	for (int y = 0; y < value.height; y++)
		for (int x = 0; x < value.width; x++)
			if (value.at(x, y) >= 0.5f) {
				x0 = std::min(x0, x);
				y0 = std::min(y0, y);
				x1 = std::max(x1, x);
				y1 = std::max(y1, y);
			}
	if (x1 < 0) return out;
	// 形からの符号つき距離（外が正。相手の px）。形が画像の端まであるときのために、外に1px足す
	const int sw = x1 - x0 + 3, sh = y1 - y0 + 3;
	ImageF shape(sw, sh, 0.0f), dist;
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++) shape.at(x - x0 + 1, y - y0 + 1) = value.at(x, y) >= 0.5f ? 1.0f : 0.0f;
	Image<int16_t> gx, gy;
	shape_geometry(shape, dist, gx, gy, threads);
	double thick = 0.0;
	for (float d : dist.pixels) thick = std::max(thick, static_cast<double>(-d));
	const double ox = x0 - 1.0 - value.width * 0.5, oy = y0 - 1.0 - value.height * 0.5;	 // 相手の中心からの、dist の左上
	// この画像の位置（中心から。出力の px）の、形からの距離（相手の px）
	auto distance = [&](const Placement& p, double x, double y) {
		const double qx = p.m[0] * x + p.m[1] * y + p.x - ox - 0.5, qy = p.m[2] * x + p.m[3] * y + p.y - oy - 0.5;
		const double cx = std::clamp(qx, 0.0, sw - 1.0), cy = std::clamp(qy, 0.0, sh - 1.0);
		const int ix = std::min(static_cast<int>(cx), sw - 2), iy = std::min(static_cast<int>(cy), sh - 2);
		const float fx = static_cast<float>(cx - ix), fy = static_cast<float>(cy - iy);
		const float* a = &dist.pixels[dist.index(ix, iy)];
		const float top = a[0] + (a[1] - a[0]) * fx, bottom = a[sw] + (a[sw + 1] - a[sw]) * fx;
		return top + (bottom - top) * fy + std::hypot(qx - cx, qy - cy);
	};
	struct Box {
		double x[4], y[4];
	};
	// 相手の四角の角を、この画像の位置に直す
	auto corners = [&](const Placement& p, Box& b) {
		const double det = p.m[0] * p.m[3] - p.m[1] * p.m[2];
		if (!(std::abs(det) > 1e-9)) return false;
		for (int i = 0; i < 4; i++) {
			const double qx = ox + (i & 1 ? sw : 0) - p.x, qy = oy + (i & 2 ? sh : 0) - p.y;
			b.x[i] = (p.m[3] * qx - p.m[1] * qy) / det;
			b.y[i] = (-p.m[2] * qx + p.m[0] * qy) / det;
		}
		return true;
	};
	double done_t = 0.0, done_u = 0.0;
	const double hw = width * 0.5, hh = height * 0.5;
	auto stamp = [&](const Placement& p, const Box& b, double t, double u, const Placement* before, double bt, double bu) {
		const double left = *std::min_element(b.x, b.x + 4) * scale + hw, right = *std::max_element(b.x, b.x + 4) * scale + hw;
		const double upper = *std::min_element(b.y, b.y + 4) * scale + hh, lower = *std::max_element(b.y, b.y + 4) * scale + hh;
		const int ax = static_cast<int>(std::clamp(std::floor(left) - 1.0, 0.0, static_cast<double>(width))), bx = static_cast<int>(std::clamp(std::ceil(right) + 1.0, 0.0, static_cast<double>(width)));
		const int ay = static_cast<int>(std::clamp(std::floor(upper) - 1.0, 0.0, static_cast<double>(height))), by = static_cast<int>(std::clamp(std::ceil(lower) + 1.0, 0.0, static_cast<double>(height)));
		const int rows = static_cast<long long>(bx - ax) * (by - ay) > 100000 ? threads : 1;
		parallel_for(std::max(by - ay, 0), rows, [&](int r0, int r1) {
			for (int y = ay + r0; y < ay + r1; y++)
				for (int x = ax; x < bx; x++) {
					const size_t i = t_of->index(x, y);
					if (t_of->pixels[i] != kNever) continue;
					const double px = (x + 0.5 - hw) / scale, py = (y + 0.5 - hh) / scale;
					const double in = -distance(p, px, py);
					if (in < 0.0) continue;
					// 前の位置の縁から、今の位置の縁までの、どこにいるか
					double k = 1.0;
					if (before) {
						const double out = std::max(distance(*before, px, py), 0.0);
						k = out / std::max(out + in, 1e-9);
					}
					t_of->pixels[i] = static_cast<float>(bt + (t - bt) * k);
					u_of->pixels[i] = static_cast<float>(bu + (u - bu) * k);
				}
		});
	};
	// 始まる前（時刻が進まない間）に動いた分は数えない
	size_t first = 0;
	while (first + 1 < frames.size() && frames[first + 1].at.t == frames[0].at.t && frames[first + 1].at.u == frames[0].at.u) first++;
	// 計算の量の上限：ぜんぶで約3億ピクセル
	double work = 0.0;
	for (int pass = 0; pass < 2; pass++) {
		const double wide = pass == 0 ? 1.0 : std::max(1.0, work / 3e8);
		const Placement* last = nullptr;
		Box last_box{};
		done_t = frames[first].at.t;
		done_u = frames[first].at.u;
		for (size_t k = first; k < frames.size(); k++) {
			const Placement& p = frames[k].place;
			Box b{};
			if (!p.on || !corners(p, b)) {
				last = nullptr;
				continue;
			}
			const double t = std::max(frames[k].at.t, done_t), u = std::max(frames[k].at.u, done_u);
			double move = 0.0;
			for (int i = 0; i < 4 && last; i++) move = std::max(move, std::hypot(b.x[i] - last_box.x[i], b.y[i] - last_box.y[i]));
			const double size = std::sqrt(std::abs(p.m[0] * p.m[3] - p.m[1] * p.m[2]));	 // この画像の1px が、相手の何 px か
			const double step = std::max(1.0 / scale, thick * 0.5 / size) * wide;
			const int n = last ? static_cast<int>(std::ceil(std::min(move / step, 4096.0))) : 1;
			const double area = std::abs((*std::max_element(b.x, b.x + 4) - *std::min_element(b.x, b.x + 4)) * (*std::max_element(b.y, b.y + 4) - *std::min_element(b.y, b.y + 4))) * scale * scale;
			if (pass == 0) {
				work += n * std::min(area, static_cast<double>(width) * height);
			} else {
				Placement from = last ? *last : p;
				double ft = done_t, fu = done_u;
				for (int j = 1; j <= n; j++) {
					const double x = static_cast<double>(j) / n;
					auto mix = [x](double c, double d) { return c + (d - c) * x; };
					Placement q = p;
					Box qb = b;
					if (last && j < n) {
						for (int i = 0; i < 4; i++) q.m[i] = mix(last->m[i], p.m[i]);
						q.x = mix(last->x, p.x);
						q.y = mix(last->y, p.y);
						if (!corners(q, qb)) continue;
					}
					const double qt = last ? mix(done_t, t) : t, qu = last ? mix(done_u, u) : u;
					stamp(q, qb, qt, qu, last ? &from : nullptr, last ? ft : t, last ? fu : u);
					from = q;
					ft = qt;
					fu = qu;
				}
			}
			last = &p;
			last_box = b;
			done_t = t;
			done_u = u;
		}
	}
	for (size_t i = 0; i < t_of->pixels.size(); i++)
		if (t_of->pixels[i] != kNever) out.strength.pixels[i] = 1.0f;
	return out;
}

} // namespace af2
