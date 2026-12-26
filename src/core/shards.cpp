#include "core/shards.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "core/arrival.h"
#include "core/fmm.h"
#include "core/half.h"
#include "core/parallel.h"

namespace af2 {

namespace {

float hash01(int x, int y, uint32_t seed) {
	uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	h ^= h >> 16;
	return static_cast<float>(h) / 4294967295.0f;
}

struct CellId {
	int x = 0, y = 0;
};

// (x, y)（画像の中心から）が入る割れ目の番号
CellId cell_of(double x, double y, const ShardParams& p) {
	const double s = p.size;
	switch (p.shape) {
	case ShardShape::Square: return CellId{ static_cast<int>(std::floor(x / s)), static_cast<int>(std::floor(y / s)) };
	case ShardShape::Triangle: {
		// 上向きと下向きの正三角形（一辺 s）
		const double hgt = s * 0.86602540378;
		const int row = static_cast<int>(std::floor(y / hgt));
		const double fy = y / hgt - row, sx = x / s - (row & 1) * 0.5;
		const double u = sx - fy * 0.5, col = std::floor(u);
		return CellId{ static_cast<int>(col) * 2 + (u - col + fy > 1.0 ? 1 : 0), row };
	}
	case ShardShape::Hex: {
		// 横幅 s の六角形（とがった方が上）。軸座標で丸める
		const double size = s / 1.73205080757;
		const double q = (x * 0.57735026919 - y / 3.0) / size, r = y * 2.0 / 3.0 / size;
		double rx = std::round(q), ry = std::round(-q - r), rz = std::round(r);
		const double dx = std::abs(rx - q), dy = std::abs(ry + q + r), dz = std::abs(rz - r);
		if (dx > dy && dx > dz) rx = -ry - rz;
		else if (dy <= dz) rz = -rx - ry;
		return CellId{ static_cast<int>(rx), static_cast<int>(rz) };
	}
	default: break;
	}
	// 割れ目：マスごとに1つずつ、ずらした点。いちばん近い点の番号
	const int cx = static_cast<int>(std::floor(x / s)), cy = static_cast<int>(std::floor(y / s));
	CellId best;
	double dist = 1e30;
	for (int j = -2; j <= 2; j++) {
		for (int i = -2; i <= 2; i++) {
			const int gx = cx + i, gy = cy + j;
			const double px = (gx + 0.5 + (hash01(gx, gy, p.seed + 1u) - 0.5) * 0.95) * s, py = (gy + 0.5 + (hash01(gx, gy, p.seed + 2u) - 0.5) * 0.95) * s;
			const double d = (px - x) * (px - x) + (py - y) * (py - y);
			if (d < dist) {
				dist = d;
				best = CellId{ gx, gy };
			}
		}
	}
	return best;
}

// 細かすぎるかけらは、描く数の上限（タイルごとの数・表の大きさ）を超えて抜けてしまうので、下限をつける。area：割る形の面積
double fit_size(const ShardParams& p, double area) {
	const double unit = p.shape == ShardShape::Triangle ? 0.433 : p.shape == ShardShape::Hex ? 0.866 : 1.0;	 // 大きさ1のかけらの面積
	return std::max({ p.size, std::sqrt(25.0 / unit), std::sqrt(area / (kMaxShards * unit)) });
}

} // namespace

void split_shards(const ImageF& alpha, const Image<int32_t>* part, const ShardParams& p, ImageF& t, ImageF& speed, ShardMap& out, int threads) {
	const int w = alpha.width, h = alpha.height;
	const size_t n = alpha.pixels.size();
	out = ShardMap{};
	out.width = w;
	out.height = h;
	out.id.assign(n * 4, 0);
	auto target = [&](size_t i) { return alpha.pixels[i] > kMinCover && t.pixels[i] != kNever; };
	size_t area = 0;
	for (size_t i = 0; i < n; i++) area += target(i) ? 1 : 0;
	ShardParams fit = p;
	fit.size = fit_size(p, static_cast<double>(area));
	std::vector<CellId> cell(n);
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = alpha.index(x, y);
				if (target(i)) cell[i] = cell_of(x + 0.5 - w * 0.5, y + 0.5 - h * 0.5, fit);
			}
		}
	});
	// 番号をつける（出てきた順）
	std::unordered_map<uint64_t, int> index;
	std::vector<int32_t> number(n, -1);
	struct Sum {
		double t = 0.0, n = 0.0;
		int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
		CellId id;
	};
	std::vector<Sum> sums;
	uint64_t last_key = ~uint64_t{ 0 };
	int last = -1;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const size_t i = alpha.index(x, y);
			if (!target(i)) continue;
			const int part_id = part ? part->pixels[i] : 0;
			const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(cell[i].x) & 0x3ffffu) << 32) | (static_cast<uint64_t>(static_cast<uint32_t>(cell[i].y) & 0x3ffffu) << 14) |
								 static_cast<uint64_t>(part_id & 0x3fff);
			if (key != last_key) {
				const auto [it, added] = index.emplace(key, static_cast<int>(sums.size()));
				if (added) {
					sums.emplace_back();
					sums.back().id = cell[i];
					Shard s;
					s.part = part_id;
					out.shards.push_back(s);
				}
				last_key = key;
				last = it->second;
			}
			number[i] = last;
			Sum& s = sums[static_cast<size_t>(last)];
			const double a = std::max(alpha.pixels[i], 0.05f);
			s.t += t.pixels[i] * a;
			s.n += a;
			s.x0 = std::min(s.x0, x);
			s.y0 = std::min(s.y0, y);
			s.x1 = std::max(s.x1, x);
			s.y1 = std::max(s.y1, y);
		}
	}
	for (size_t k = 0; k < sums.size(); k++) {
		const Sum& s = sums[k];
		Shard& d = out.shards[k];
		d.x = static_cast<float>((s.x0 + s.x1 + 1) * 0.5);
		d.y = static_cast<float>((s.y0 + s.y1 + 1) * 0.5);
		d.reach = static_cast<float>(std::hypot((s.x1 - s.x0 + 1) * 0.5, (s.y1 - s.y0 + 1) * 0.5));
		for (int r = 0; r < 3; r++) d.rand[r] = hash01(s.id.x, s.id.y, p.seed + 41u + static_cast<uint32_t>(r) * 7u);
		d.t = static_cast<float>(s.t / s.n + hash01(s.id.x, s.id.y, p.seed + 31u) * p.vary * p.width);
	}
	parallel_for(h, threads, [&](int y0, int y1) {
		for (size_t i = static_cast<size_t>(y0) * w; i < static_cast<size_t>(y1) * w; i++) {
			if (number[i] < 0) continue;
			t.pixels[i] = out.shards[static_cast<size_t>(number[i])].t;
			speed.pixels[i] = 1.0f;
			put_split(&out.id[i * 4], number[i] + 1, kTableWidth);
		}
	});
}

double shard_reach(const ShardParams& p, const ShardPose& pose, int w, int h) {
	if (!(p.size > 0.0)) return 0.0;
	// 回る・大きくなる（最大1.42倍）分。割れ目のかけらは大きさの2倍近くまで広がる
	const double size = fit_size(p, static_cast<double>(w) * h);
	return pose.fly ? size * 1.5 + pose.distance : size;
}

void pose_shards(const ShardMap& map, const std::vector<double>& now, const std::vector<double>& gone, const ShardPose& pose, ShardFrame& out) {
	out = ShardFrame{};
	out.settled = true;
	out.cells.assign((map.shards.size() + 1) * 8, 0);  // 0番 = かけらの外
	std::vector<TileBox> boxes;
	struct Moving {
		float t;
		int id;
		float dx, dy, reach;
	};
	std::vector<Moving> moving;
	const double width = std::max(pose.width, 1e-3);
	for (size_t k = 0; k < map.shards.size(); k++) {
		const Shard& s = map.shards[k];
		uint16_t* c = &out.cells[(k + 1) * 8];
		put_split(&c[4], s.x, 64.0);
		put_split(&c[6], s.y, 64.0);
		const size_t part = static_cast<size_t>(std::max(s.part, 0));
		const double x = (now[std::min(part, now.size() - 1)] - s.t) / width;
		const double y = gone.empty() ? 0.0 : std::max((gone[std::min(part, gone.size() - 1)] - s.t) / width, 0.0);  // 退場の進み具合
		if (!(x > 0.0) || y >= 1.0) {
			out.settled = false;
			continue;
		}
		if (x >= 1.0 && y <= 0.0) {
			c[0] = float_to_half(2.0f);
			continue;
		}
		out.settled = false;
		// 減速しながら落ち着く。退場は加速しながら離れる
		const double in = 1.0 - std::min(x, 1.0), rest = std::max(in * in * in, y * y * y);
		const double angle = (s.rand[0] - 0.5) * 2.0 * (0.5 + 0.5 * s.rand[2]) * pose.spin_deg * rest * 3.14159265358979323846 / 180.0;
		const double scale = pose.fly ? 1.0 + 0.6 * (s.rand[2] - 0.3) * rest : std::max(1.0 - rest, 1e-3);
		const double way = s.rand[1] * 2.0 * 3.14159265358979323846, far = pose.fly ? pose.distance * (0.4 + 0.6 * s.rand[2]) * rest : 0.0;
		c[0] = float_to_half(pose.fly ? static_cast<float>(std::min({ x * 4.0, (1.0 - y) * 4.0, 1.0 })) : 1.0f);
		c[1] = float_to_half(static_cast<float>(std::cos(angle)));
		c[2] = float_to_half(static_cast<float>(std::sin(angle)));
		c[3] = float_to_half(static_cast<float>(scale));
		moving.push_back(Moving{ s.t, static_cast<int>(k) + 1, static_cast<float>(std::cos(way) * far), static_cast<float>(std::sin(way) * far),
								 static_cast<float>(s.reach * scale + 1.5) });
	}
	// 新しいかけらほど上に描く
	std::stable_sort(moving.begin(), moving.end(), [](const Moving& a, const Moving& b) { return a.t < b.t; });
	for (const Moving& m : moving) {
		const Shard& s = map.shards[static_cast<size_t>(m.id - 1)];
		uint16_t v[4];
		put_split(v, m.id, kTableWidth);
		v[2] = float_to_half(m.dx);
		v[3] = float_to_half(m.dy);
		out.move.insert(out.move.end(), v, v + 4);
		boxes.push_back(TileBox{ s.x + m.dx - m.reach, s.y + m.dy - m.reach, s.x + m.dx + m.reach, s.y + m.dy + m.reach });
	}
	out.moving = static_cast<int>(moving.size());
	build_tiles(boxes, map.width, map.height, 96, out.tiles);
	out.cell_rows = pad_table(out.cells);
	out.move_rows = pad_table(out.move);
}

} // namespace af2
