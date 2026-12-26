#include "core/parts.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

#include "core/bridge.h"
#include "core/distance.h"
#include "core/half.h"
#include "core/parallel.h"

namespace af2 {

void split_parts(const ImageF& reach, Image<int32_t>& part, std::vector<Part>& parts, std::vector<Source>& loose, int threads) {
	const int w = reach.width, h = reach.height;
	Image<uint8_t> mask(w, h, 0);
	for (size_t i = 0; i < mask.pixels.size(); i++) mask.pixels[i] = reach.pixels[i] >= 0.5f ? 1 : 0;
	std::vector<int32_t> label;
	const int all = label_components(mask, label), count = std::min(all, kMaxParts);
	loose.clear();
	part = Image<int32_t>(w, h, 0);
	parts.assign(1, Part{ 0.0, 0.0, static_cast<double>(w), static_cast<double>(h), 0.0 });
	if (count <= 0) return;
	const double inf = std::numeric_limits<double>::infinity();
	parts.assign(static_cast<size_t>(count), Part{ inf, inf, -inf, -inf, 0.0 });
	int32_t next = count;  // 番号は、左上から出てくる順に付いている
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			int32_t& id = label[mask.index(x, y)];
			if (id < 0) continue;
			if (id == next) {
				loose.push_back(Source{ x + 0.5, y + 0.5, 1.0, 0.0, count - 1 });
				next++;
			}
			id = std::min(id, count - 1);
			parts[static_cast<size_t>(id)].add(x, y);
		}
	}
	if (count == 1) return;	 // 番号は全部0
	Image<int32_t> nearest;
	nearest_marked(mask, nearest, threads);
	parallel_for(h, threads, [&](int y0, int y1) {
		const size_t e = static_cast<size_t>(y1) * static_cast<size_t>(w);
		for (size_t i = static_cast<size_t>(y0) * static_cast<size_t>(w); i < e; i++)
			part.pixels[i] = label[static_cast<size_t>(nearest.pixels[i])];
	});
}

std::vector<double> part_ranks(const std::vector<Part>& parts, PartOrder order, uint32_t seed, double width, double height) {
	const size_t n = parts.size();
	std::vector<double> rank(n, 0.0);
	if (n <= 1) return rank;
	if (parts[0].group >= 0) {
		// 同じ色を一緒に：合わせた物どうしの順位を、それぞれのかたまりに付ける
		std::vector<Part> whole;
		for (const Part& p : parts) {
			if (static_cast<size_t>(p.group) >= whole.size()) whole.resize(static_cast<size_t>(p.group) + 1, Part{ 1e30, 1e30, -1e30, -1e30 });
			Part& q = whole[static_cast<size_t>(p.group)];
			const double area = q.area + p.area, k = area > 0.0 ? p.area / area : 0.0;
			q.x0 = std::min(q.x0, p.x0);
			q.y0 = std::min(q.y0, p.y0);
			q.x1 = std::max(q.x1, p.x1);
			q.y1 = std::max(q.y1, p.y1);
			q.r += (p.r - q.r) * k;
			q.g += (p.g - q.g) * k;
			q.b += (p.b - q.b) * k;
			q.area = area;
		}
		const std::vector<double> of = part_ranks(whole, order, seed, width, height);
		for (size_t i = 0; i < n; i++) rank[i] = of[static_cast<size_t>(parts[i].group)];
		return rank;
	}
	std::vector<size_t> at(n);
	std::iota(at.begin(), at.end(), size_t{ 0 });
	if (order == PartOrder::Random) {
		// Fisher–Yates（char_order.cpp と同じ乱数）
		uint64_t s = (static_cast<uint64_t>(seed) << 32) ^ static_cast<uint64_t>(n) ^ 0x9A27ull;
		auto next = [&s]() {
			uint64_t z = (s += 0x9E3779B97F4A7C15ull);
			z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
			z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
			return z ^ (z >> 31);
		};
		for (size_t i = n - 1; i > 0; i--) std::swap(at[i], at[static_cast<size_t>(next() % (i + 1))]);
		for (size_t i = 0; i < n; i++) rank[at[i]] = static_cast<double>(i);
		return rank;
	}
	auto key = [&](const Part& p) {
		switch (order) {
		case PartOrder::Right: return -p.cx();
		case PartOrder::Top: return p.cy();
		case PartOrder::Bottom: return -p.cy();
		case PartOrder::Center: return std::hypot(p.cx() - width * 0.5, p.cy() - height * 0.5);
		case PartOrder::Outside: return -std::hypot(p.cx() - width * 0.5, p.cy() - height * 0.5);
		case PartOrder::Large: return -p.area;
		case PartOrder::Small: return p.area;
		case PartOrder::Bright: return -p.luma();
		case PartOrder::Dark: return p.luma();
		default: return p.cx();
		}
	};
	const double same = order == PartOrder::Large || order == PartOrder::Small	? 0.0
						: order == PartOrder::Bright || order == PartOrder::Dark ? 0.5 / 255.0
																				 : 1.0;
	std::vector<double> keys(n);
	for (size_t i = 0; i < n; i++) keys[i] = key(parts[i]);
	std::stable_sort(at.begin(), at.end(), [&](size_t a, size_t b) { return keys[a] < keys[b]; });
	double r = 0.0, first = keys[at[0]];
	for (size_t i = 1; i < n; i++) {
		if (keys[at[i]] - first > same) {
			r += 1.0;
			first = keys[at[i]];
		}
		rank[at[i]] = r;
	}
	return rank;
}

std::vector<Source> part_sources(const ImageF& mask, const Image<int32_t>& part, const std::vector<Part>& parts,
								 const std::vector<Source>& offsets) {
	const size_t k = offsets.size();
	std::vector<Source> out;
	std::vector<double> best;
	for (size_t p = 0; p < parts.size(); p++) {
		for (Source s : offsets) {
			s.x += parts[p].cx();
			s.y += parts[p].cy();
			s.part = static_cast<int>(p);
			const int px = static_cast<int>(std::floor(s.x)), py = static_cast<int>(std::floor(s.y));
			const bool inside = mask.inside(px, py) && mask.at(px, py) >= 0.5f && part.at(px, py) == s.part;
			best.push_back(inside ? -1.0 : std::numeric_limits<double>::infinity());
			out.push_back(s);
		}
	}
	// 中に無い点を、そのかたまりのいちばん近いピクセルの中心へ（画像を1回なめるだけ）
	std::vector<std::pair<double, double>> to(out.size());
	for (int y = 0; y < mask.height; y++) {
		for (int x = 0; x < mask.width; x++) {
			const size_t i = mask.index(x, y);
			if (mask.pixels[i] < 0.5f) continue;
			const size_t base = static_cast<size_t>(part.pixels[i]) * k;
			for (size_t j = base; j < base + k; j++) {
				if (best[j] < 0.0) continue;
				const double dx = x + 0.5 - out[j].x, dy = y + 0.5 - out[j].y;
				const double d = dx * dx + dy * dy;
				if (d < best[j]) {
					best[j] = d;
					to[j] = { x + 0.5, y + 0.5 };
				}
			}
		}
	}
	std::vector<Source> placed;
	placed.reserve(out.size());
	for (size_t j = 0; j < out.size(); j++) {
		if (best[j] == std::numeric_limits<double>::infinity()) continue;  // 置ける所が無い
		if (best[j] >= 0.0) {
			out[j].x = to[j].first;
			out[j].y = to[j].second;
		}
		placed.push_back(out[j]);
	}
	return placed;
}

std::vector<int> parts_without_seed(const ImageF& initial, const Image<int32_t>& part, int count) {
	std::vector<uint8_t> seen(static_cast<size_t>(std::max(count, 0)), 0);
	for (size_t i = 0; i < initial.pixels.size(); i++)
		if (initial.pixels[i] != kNever) seen[static_cast<size_t>(part.pixels[i])] = 1;
	std::vector<int> out;
	for (int p = 0; p < count; p++)
		if (!seen[static_cast<size_t>(p)]) out.push_back(p);
	return out;
}

void put_part_value(uint16_t* p, double value, double scale) {
	const double u = std::clamp(value / scale, -static_cast<double>(kPartFar), static_cast<double>(kPartFar));
	p[0] = float_to_half(static_cast<float>(u));
	p[1] = float_to_half(static_cast<float>((u - half_to_float(p[0])) * kLoScale));
}

float get_part_value(const uint16_t* p, float scale) {
	const float hi = half_to_float(p[0]);
	if (hi > 50000.0f) return 1e30f;
	if (hi < -50000.0f) return -1e30f;
	return (hi + half_to_float(p[1]) / kLoScale) * scale;
}

void build_part_table(const std::vector<PartClock>& clocks, const std::vector<std::vector<Band>>& rows, double t_scale, double sec_scale,
					  std::vector<uint16_t>& out) {
	const size_t n = clocks.size();
	out.assign(n * 4 * (kPartHeadRows + rows.size()), 0);
	for (size_t p = 0; p < n; p++) {
		const PartClock& c = clocks[p];
		put_part_value(&out[p * 4], c.sec, sec_scale);
		put_part_value(&out[p * 4 + 2], c.t, t_scale);
		put_part_value(&out[(n + p) * 4], c.t_min, t_scale);
		put_part_value(&out[(n + p) * 4 + 2], c.t_max, t_scale);
		put_part_value(&out[(2 * n + p) * 4], c.sec_k, 1.0);
		put_part_value(&out[(2 * n + p) * 4 + 2], c.t_out, t_scale);
		put_part_value(&out[(3 * n + p) * 4], c.t_run, t_scale);
		put_part_value(&out[(3 * n + p) * 4 + 2], c.t_last, t_scale);
	}
	for (size_t r = 0; r < rows.size(); r++) {
		for (size_t p = 0; p < n; p++) {
			uint16_t* q = &out[((kPartHeadRows + r) * n + p) * 4];
			put_part_value(q, rows[r][p].t_start, t_scale);
			put_part_value(q + 2, rows[r][p].t_end, t_scale);
		}
	}
}

} // namespace af2
