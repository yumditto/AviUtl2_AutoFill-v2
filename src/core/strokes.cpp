#include "core/strokes.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/arrival.h"
#include "core/distance.h"
#include "core/fmm.h"
#include "core/parallel.h"

namespace af2 {

namespace {

// 0〜1 の乱数と、なめらかなノイズ（紙の目と、線のゆれ）
float hash01(int x, int y, uint32_t seed) {
	uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	h ^= h >> 16;
	return static_cast<float>(h) / 4294967295.0f;
}
float value_noise(float x, float y, uint32_t seed) {
	const float fx = std::floor(x), fy = std::floor(y);
	const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
	float u = x - fx, v = y - fy;
	u = u * u * (3.0f - 2.0f * u);
	v = v * v * (3.0f - 2.0f * v);
	const float a = hash01(ix, iy, seed), b = hash01(ix + 1, iy, seed), c = hash01(ix, iy + 1, seed), d = hash01(ix + 1, iy + 1, seed);
	const float top = a + (b - a) * u, bottom = c + (d - c) * u;
	return top + (bottom - top) * v;
}

struct Point {
	double x = 0.0, y = 0.0;
};

// 1行の中で続いている所。u は線の向きの位置
struct Run {
	int row = 0;
	double u0 = 0.0, u1 = 0.0;
	int up = -1, down = -1;		 // つながる上下の行（1つだけのとき）
	int ups = 0, downs = 0;		 // つながる数
};
// 続けて往復できる行の並び
struct Cell {
	std::vector<int> runs;
	bool done = false;
};

struct Blob {
	std::vector<int> pixels;	  // 形のつながり（A ≧ 0.5）
	int group = 0;				  // かたまりの番号
	float t_min = kNever;
	int first = 0;				  // いちばん早く塗られるピクセル
};

class Writer {
public:
	Writer(int w, int h) : w_(w), time(static_cast<size_t>(w) * h, kNever), time2(static_cast<size_t>(w) * h, kNever),
		press(static_cast<size_t>(w) * h, -1.0f), press2(static_cast<size_t>(w) * h, -1.0f), row_(static_cast<size_t>(w) * h, 0) {}
	void next_row() { now_++; }	 // ここからは別の線（折り返し）
	// 円い筆を a から b へ動かす。s0 = a までの道のり
	void segment(const std::vector<int>& label, int id, int h, Point a, Point b, double r, double s0) {
		const double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
		// 斜めの長い線は、四角で囲むと無駄が多いので、短く分ける
		const int n = std::max(1, static_cast<int>(std::ceil(len / std::max(r * 2.0, 4.0))));
		for (int k = 0; k < n; k++) {
			const double w0 = static_cast<double>(k) / n, w1 = static_cast<double>(k + 1) / n;
			piece(label, id, h, Point{ a.x + dx * w0, a.y + dy * w0 }, Point{ a.x + dx * w1, a.y + dy * w1 }, r, s0 + len * w0);
		}
	}

private:
	void piece(const std::vector<int>& label, int id, int h, Point a, Point b, double r, double s0) {
		const double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
		const double ux = len > 0.0 ? dx / len : 1.0, uy = len > 0.0 ? dy / len : 0.0, out = r + 0.5;
		const int x0 = std::max(0, static_cast<int>(std::floor(std::min(a.x, b.x) - out))), x1 = std::min(w_ - 1, static_cast<int>(std::max(a.x, b.x) + out));
		const int y0 = std::max(0, static_cast<int>(std::floor(std::min(a.y, b.y) - out))), y1 = std::min(h - 1, static_cast<int>(std::max(a.y, b.y) + out));
		for (int y = y0; y <= y1; y++) {
			for (int x = x0; x <= x1; x++) {
				const size_t i = static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x);
				if (label[i] != id) continue;
				const double px = x + 0.5 - a.x, py = y + 0.5 - a.y;
				const double along = std::clamp(px * ux + py * uy, 0.0, len);
				const double ox = px - ux * along, oy = py - uy * along, d2 = ox * ox + oy * oy;
				if (d2 > out * out) continue;
				// 円い筆の前の縁が着いた時
				const double cross = px * uy - py * ux, back = std::sqrt(std::max(r * r - cross * cross, 0.0));
				const double s = s0 + std::max(px * ux + py * uy - back, 0.0);
				const float at = static_cast<float>(s), push = static_cast<float>(1.0 - std::sqrt(d2) / out);
				if (row_[i] == 0) row_[i] = now_;
				if (row_[i] == now_) {
					time[i] = std::min(time[i], at);
					press[i] = std::max(press[i], push);
				} else if (push > press2[i]) {
					// 2本目からは、いちばん濃く通る線だけを使う
					press2[i] = push;
					time2[i] = at;
				}
			}
		}
	}
	int w_;

public:
	std::vector<float> time, time2;	   // 1本目と、いちばん濃い2本目からの線の、道のり（px）
	std::vector<float> press, press2;  // 線の真ん中 = 1〜縁 = 0。通らなければ −1

private:
	std::vector<int32_t> row_;	// 1本目の線の番号
	int32_t now_ = 0;
};

} // namespace

void hand_strokes(const ImageF& alpha, const ImageF& skip, const Image<int32_t>* part, int part_count, const StrokeParams& p, ImageF& t, ImageF& speed,
				  StrokeInk& ink, int threads) {
	const int w = alpha.width, h = alpha.height;
	const size_t n = alpha.pixels.size();
	ink.first = ImageF(w, h, 1.0f);
	ink.last = ImageF(w, h, 1.0f);
	ink.t_last = ImageF(w, h, 0.0f);
	const double width = std::max(p.width, 1.0), pitch = std::max(width * p.gap, 0.75);
	const double rad = p.angle_deg * 3.14159265358979323846 / 180.0;
	const double cu = std::cos(rad), su = std::sin(rad);  // 線の向き。行は (−su, cu) の向きに並ぶ
	const double rough = std::clamp(p.rough, 0.0, 1.0);

	auto target = [&](size_t i) { return alpha.pixels[i] > kMinCover && t.pixels[i] != kNever && (skip.empty() || skip.pixels[i] < 0.5f); };
	// 形のつながり（8近傍）
	std::vector<int> label(n, -1);
	std::vector<Blob> blobs;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const size_t i0 = alpha.index(x, y);
			if (label[i0] >= 0 || alpha.pixels[i0] < 0.5f || !target(i0)) continue;
			const int id = static_cast<int>(blobs.size());
			blobs.emplace_back();
			Blob& b = blobs.back();
			b.group = part ? part->pixels[i0] : 0;
			label[i0] = id;
			b.pixels.push_back(static_cast<int>(i0));
			for (size_t k = 0; k < b.pixels.size(); k++) {
				const int i = b.pixels[k], cx = i % w, cy = i / w;
				if (t.pixels[static_cast<size_t>(i)] < b.t_min) {
					b.t_min = t.pixels[static_cast<size_t>(i)];
					b.first = i;
				}
				for (int oy = -1; oy <= 1; oy++) {
					for (int ox = -1; ox <= 1; ox++) {
						const int nx = cx + ox, ny = cy + oy;
						if (!alpha.inside(nx, ny)) continue;
						const size_t j = alpha.index(nx, ny);
						if (label[j] >= 0 || alpha.pixels[j] < 0.5f || !target(j) || (part && part->pixels[j] != b.group)) continue;
						label[j] = id;
						b.pixels.push_back(static_cast<int>(j));
					}
				}
			}
		}
	}
	if (blobs.empty()) return;
	std::vector<int> order(blobs.size());
	for (size_t i = 0; i < order.size(); i++) order[i] = static_cast<int>(i);
	std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return blobs[static_cast<size_t>(a)].t_min < blobs[static_cast<size_t>(b)].t_min; });

	const size_t groups = static_cast<size_t>(std::max(part ? part_count : 1, 1));
	struct Pen {
		Point at;
		double s = 0.0;		// 今までの道のり
		bool used = false;
		float t0 = kNever, t1 = 0.0f;  // 普通の T の範囲
	};
	std::vector<Pen> pens(groups);
	for (size_t i = 0; i < n; i++) {
		if (!target(i)) continue;
		Pen& pen = pens[std::min(static_cast<size_t>(part ? part->pixels[i] : 0), groups - 1)];
		pen.t0 = std::min(pen.t0, t.pixels[i]);
		pen.t1 = std::max(pen.t1, t.pixels[i]);
	}

	Writer canvas(w, h);
	std::vector<Run> runs;
	std::vector<Cell> cells;
	std::vector<uint8_t> marks;
	for (int id : order) {
		const Blob& b = blobs[static_cast<size_t>(id)];
		Pen& pen = pens[std::min(static_cast<size_t>(b.group), groups - 1)];
		// 行と、行の中の続いている所
		auto uv = [&](int i) {
			const double x = i % w + 0.5, y = i / w + 0.5;
			return Point{ x * cu + y * su, -x * su + y * cu };
		};
		double umin = 1e30, umax = -1e30, vmin = 1e30, vmax = -1e30;
		for (int i : b.pixels) {
			const Point q = uv(i);
			umin = std::min(umin, q.x);
			umax = std::max(umax, q.x);
			vmin = std::min(vmin, q.y);
			vmax = std::max(vmax, q.y);
		}
		const int rows = std::max(1, static_cast<int>(std::ceil((vmax - vmin) / pitch + 1e-9)));
		const double row0 = (vmin + vmax - rows * pitch) * 0.5;	 // 上下の余りを同じにする
		const int cols = static_cast<int>(umax - umin) + 2;
		marks.assign(static_cast<size_t>(rows) * static_cast<size_t>(cols), 0);
		for (int i : b.pixels) {
			const Point q = uv(i);
			const int row = std::clamp(static_cast<int>((q.y - row0) / pitch), 0, rows - 1);
			marks[static_cast<size_t>(row) * static_cast<size_t>(cols) + static_cast<size_t>(q.x - umin)] = 1;
		}
		runs.clear();
		const int join = std::max(2, static_cast<int>(width));	// このくらいの切れ目は、ペンを上げずに通る
		std::vector<int> row_first(static_cast<size_t>(rows) + 1, 0);
		for (int r = 0; r < rows; r++) {
			row_first[static_cast<size_t>(r)] = static_cast<int>(runs.size());
			int last = -1;
			for (int c = 0; c < cols; c++) {
				if (!marks[static_cast<size_t>(r) * static_cast<size_t>(cols) + static_cast<size_t>(c)]) continue;
				if (last < 0 || c - last > join) runs.push_back(Run{ r, umin + c, umin + c + 1.0, -1, -1, 0, 0 });
				else runs.back().u1 = umin + c + 1.0;
				last = c;
			}
		}
		row_first[static_cast<size_t>(rows)] = static_cast<int>(runs.size());
		// 上下の行で重なる所どうしをつなぐ
		for (int r = 0; r + 1 < rows; r++) {
			int j = row_first[static_cast<size_t>(r) + 1];
			const int end_a = j, end_b = row_first[static_cast<size_t>(r) + 2];
			for (int i = row_first[static_cast<size_t>(r)]; i < end_a; i++) {
				while (j < end_b && runs[static_cast<size_t>(j)].u1 < runs[static_cast<size_t>(i)].u0) j++;
				for (int k = j; k < end_b && runs[static_cast<size_t>(k)].u0 <= runs[static_cast<size_t>(i)].u1; k++) {
					runs[static_cast<size_t>(i)].down = k;
					runs[static_cast<size_t>(i)].downs++;
					runs[static_cast<size_t>(k)].up = i;
					runs[static_cast<size_t>(k)].ups++;
				}
			}
		}
		// 1対1でつながる行をまとめる（分かれ目と合わさる所で切る）
		cells.clear();
		for (size_t i = 0; i < runs.size(); i++) {
			const Run& r = runs[i];
			if (r.ups == 1 && runs[static_cast<size_t>(r.up)].downs == 1) continue;	 // 途中の行
			cells.emplace_back();
			for (int k = static_cast<int>(i);;) {
				cells.back().runs.push_back(k);
				const Run& c = runs[static_cast<size_t>(k)];
				if (c.downs != 1 || runs[static_cast<size_t>(c.down)].ups != 1) break;
				k = c.down;
			}
		}
		auto to_xy = [&](double u, double v) { return Point{ u * cu - v * su, u * su + v * cu }; };
		auto row_v = [&](int row) { return row0 + (row + 0.5) * pitch + (hash01(row, id, p.seed + 71u) - 0.5f) * rough * pitch * 0.5; };
		auto end_of = [&](const Run& r, bool right) { return to_xy(right ? r.u1 : r.u0, row_v(r.row)); };

		const Point birth{ b.first % w + 0.5, b.first / w + 0.5 };
		if (!pen.used) pen.at = birth;	// 1つ目は、普通に塗り始める所から
		// 次に塗る所：今のペンの位置に、入り口（最初と最後の行の、左右の端）がいちばん近い所。多すぎるときは並びの順
		const bool greedy = cells.size() <= 1500;
		for (size_t step = 0; step < cells.size(); step++) {
			size_t pick = step;
			bool from_bottom = false, from_right = false;
			double best = 1e30;
			for (size_t c = greedy ? 0 : step; c < (greedy ? cells.size() : step + 1); c++) {
				if (cells[c].done) continue;
				for (int k = 0; k < 4; k++) {
					const Run& r = runs[static_cast<size_t>(k & 1 ? cells[c].runs.back() : cells[c].runs.front())];
					const Point e = end_of(r, (k & 2) != 0);
					const double d = std::hypot(e.x - pen.at.x, e.y - pen.at.y);
					if (d < best) {
						best = d;
						pick = c;
						from_bottom = (k & 1) != 0;
						from_right = (k & 2) != 0;
					}
				}
			}
			Cell& cell = cells[pick];
			cell.done = true;
			bool right = from_right;  // 今いる側
			bool down = false;		  // ペンが紙に付いている
			for (size_t k = 0; k < cell.runs.size(); k++) {
				canvas.next_row();
				const Run& r = runs[static_cast<size_t>(from_bottom ? cell.runs[cell.runs.size() - 1 - k] : cell.runs[k])];
				const double v = row_v(r.row), len = r.u1 - r.u0;
				// 端は少しはみ出したり、足りなかったりする（はみ出した分は形で切れる）
				const double e0 = (hash01(r.row, id, p.seed + 11u) - 0.35f) * rough * width * 0.6, e1 = (hash01(r.row, id, p.seed + 23u) - 0.35f) * rough * width * 0.6;
				const double ua = right ? r.u1 + e1 : r.u0 - e0, ub = right ? r.u0 - e0 : r.u1 + e1;
				const double thick = width * 0.5 * (1.0 + (hash01(r.row, id, p.seed + 37u) - 0.5f) * rough * 0.3);
				const int n_seg = rough > 0.0 ? std::clamp(static_cast<int>(len / (width * 1.5)), 1, 64) : 1;
				for (int q = 0; q <= n_seg; q++) {
					const double u = ua + (ub - ua) * q / n_seg;
					const double sway = (value_noise(static_cast<float>(u / (width * 5.0)), static_cast<float>(r.row) * 7.3f, p.seed + 53u) - 0.5f) * rough * pitch * 0.7;
					// 折り返しがとがるように、次の行の方へ少し斜めに進む
					const double slant = (static_cast<double>(q) / n_seg * 2.0 - 1.0) * pitch * (from_bottom ? -0.4 : 0.4);
					const Point next = to_xy(u, v + sway + slant);
					const double d = std::hypot(next.x - pen.at.x, next.y - pen.at.y);
					if (down) {
						canvas.segment(label, id, h, pen.at, next, thick, pen.s);
						pen.s += d;
					} else {
						if (pen.used) pen.s += d * 0.5;	 // ペンを上げて動く間は速い
						pen.used = true;
						down = true;
						canvas.segment(label, id, h, next, next, thick, pen.s);
					}
					pen.at = next;
				}
				right = !right;
			}
		}
	}

	// 線が通らなかったすき間は、近い線と同じ時にする（濃さは0）。薄い縁は、近い所と同じ濃さにする
	Image<uint8_t> drawn(w, h, 0);
	bool holes = false;
	for (size_t i = 0; i < n; i++) {
		drawn.pixels[i] = canvas.time[i] != kNever ? 1 : 0;
		holes = holes || (!drawn.pixels[i] && target(i));
	}
	Image<int32_t> nearest;
	if (holes) nearest_marked(drawn, nearest, threads);
	const float grain = static_cast<float>(std::clamp(p.grain, 0.0, 1.0)), r = static_cast<float>(width * 0.5);
	// 紙の目のくぼみの深さ。線の濃さがこれより上なら色が付く。縁ほど色が付きにくい
	const float bare = 0.08f + grain * (0.72f - 0.26f * grain);
	parallel_for(h, threads, [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = alpha.index(x, y);
				if (!target(i)) continue;
				size_t j = i;
				bool gap = false;
				if (!drawn.pixels[i]) {
					if (nearest.pixels[i] < 0) continue;
					j = static_cast<size_t>(nearest.pixels[i]);
					if (part && part->pixels[j] != part->pixels[i]) continue;
					gap = alpha.pixels[i] >= 0.5f;
				}
				const size_t g = std::min(static_cast<size_t>(part ? part->pixels[i] : 0), groups - 1);
				const Pen& pen = pens[g];
				const double range = std::max(static_cast<double>(pen.t1) - pen.t0, 1.0), scale = range / std::max(pen.s, 1.0);
				t.pixels[i] = static_cast<float>(pen.t0 + canvas.time[j] * scale);
				speed.pixels[i] = static_cast<float>(std::clamp(1.0 / scale, 1e-3, 1000.0));
				float paper = 0.0f;
				if (grain > 0.0f) {
					const float fx = static_cast<float>(x), fy = static_cast<float>(y);
					paper = value_noise(fx / 1.3f, fy / 1.3f, p.seed + 101u) * 0.6f + value_noise(fx / 3.1f, fy / 3.1f, p.seed + 103u) * 0.4f;
				}
				auto density = [&](float press) {
					if (gap || press < 0.0f) return 0.0f;
					const float edge = std::min(press * (r + 0.5f), 1.0f);	// 線の縁はなめらかに（1px）
					if (!(grain > 0.0f)) return edge;
					const float soft = (1.0f - press) * (1.0f - press);
					return edge * std::clamp((paper - bare - grain * 0.3f * soft) * 5.0f + 0.5f, 0.0f, 1.0f);
				};
				const float first = density(canvas.press[j]), last = density(std::max(canvas.press[j], canvas.press2[j]));
				ink.first.pixels[i] = first;
				ink.last.pixels[i] = last;
				ink.t_last.pixels[i] = last > first ? static_cast<float>(pen.t0 + canvas.time2[j] * scale) : 0.0f;
			}
		}
	});
}

} // namespace af2
