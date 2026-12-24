// 描く塗りを減らす計画：見た目が変わらない塗りを、GPU に送る前に外す
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "core/fill.h"

namespace af2 {

// 先端が、見えている所を通り始める t と、通り終わる t（S16）。
// 先端の前後 px（ぼかし・網点・縁取りなど）は、遅い所（F が小さい所）では t で px ÷ F になる。
// 全部のピクセルを px ごとに調べなくて済むように、F を √2 倍ごとの段に分けて、T の範囲と量（アルファの合計）を持つ。
// 形の縁の薄いピクセルも F が小さいので、合わせて全体の2%に満たない遅い段は、F = 1 として扱う（見えない縁のために時間を使わない）
struct FrontRange {
	static constexpr int kSteps = 16;
	float lo[kSteps], hi[kSteps], mass[kSteps];
	FrontRange() {
		std::fill(lo, lo + kSteps, 1e30f);
		std::fill(hi, hi + kSteps, -1e30f);
		std::fill(mass, mass + kSteps, 0.0f);
	}
	static int step_of(float f) {
		uint32_t bits = 0;
		std::memcpy(&bits, &f, sizeof(bits));
		const int up = 2 * (static_cast<int>(bits >> 23) - 127) + ((bits & 0x7fffffu) >= 0x3504f4u ? 1 : 0);  // ⌊2·log2 F⌋
		return std::clamp(-up, 0, kSteps - 1);
	}
	void add(float t, float f, float alpha) {
		const int k = step_of(f);
		lo[k] = std::min(lo[k], t);
		hi[k] = std::max(hi[k], t);
		mass[k] += alpha;
	}
	void add(const FrontRange& o) {
		for (int k = 0; k < kSteps; k++) {
			lo[k] = std::min(lo[k], o.lo[k]);
			hi[k] = std::max(hi[k], o.hi[k]);
			mass[k] += o.mass[k];
		}
	}
	// 先端の前 before px から後ろ after px まで見た目が変わるとき、最初に変わる t と、全部落ち着く t。
	// reach：塗りの先端が届く所まで（その先はまだ見えていないので、数えない）。ahead：塗りの拡大で、それより先へ進む px
	void span(double before, double after, double reach, double ahead, double& first, double& last) const {
		double all = 0.0, slow = 0.0;
		for (int k = 0; k < kSteps; k++) all += mass[k];
		first = 1e30;
		last = -1e30;
		for (int k = kSteps - 1; k >= 0; k--) {
			slow += mass[k];
			if (lo[k] >= 1e30f) continue;
			const double wide = slow >= all * 0.02 ? std::exp2(0.5 * k) : 1.0;	// 1 ÷ F
			const double seen = reach + (after + ahead) * wide;
			if (lo[k] > seen) continue;
			first = std::min(first, lo[k] - before * wide);
			last = std::max(last, std::min<double>(hi[k], seen) + after * wide);
		}
		if (first > last) first = -before, last = after;  // 見えている物が無い
	}
};

// 見えて（A > 0）いて届いた所の、T と F の範囲
struct VisibleRange {
	float t_min = 0.0f, t_max = 0.0f;
	float f_min = 1.0f;		   // 届いた所の F の最小
	bool all_reached = false;  // 見えている所が全部届いた（1つも無ければ false）
	FrontRange front;
};

// 塗り1つ（重ねる順に並べて渡す）
struct PlanFill {
	int index = 0;			// 塗りの番号
	Blend blend = Blend::Normal;
	float opacity = 1.0f;
	bool opaque = false;	// 塗った所のアルファが必ず1（元画像、不透明な単色・グラデーション）
	bool original = false;	// 塗り方「元画像」
	bool started = false;	// 帯が1つでも始まっている
	bool full = false;		// 届いた所を全部、1で覆っている（bands_full）
	double grow = 0.0, blur = 0.0, displace = 0.0;	// px
	bool keep_shape = false;
};

struct FillPlan {
	std::vector<int> draw;	   // 描く塗りの番号（重ねる順）
	bool source_only = false;  // 結果が元画像と同じ（元画像の塗りが全部を覆っていて、ほかに見える物が無い）
};

// 帯のどれかが、範囲 r の全部を1で覆っているか。
// soft：先端から1になるまでの px（網点の幅・縁のぼかし・アンチエイリアス・ゆらぎ）
bool bands_full(const std::vector<Band>& bands, const VisibleRange& r, double soft);

// fills を下から順に重ねた結果が変わらないように、描かなくてよい塗りを外す
FillPlan plan_fills(const std::vector<PlanFill>& fills, bool all_reached);

// 重ねる順の入れ替え（S15）。order[k] = 塗り k の「順序」（小さいほど下。同じなら番号の小さい方が下）
// 塗り target を step 個上（負なら下）へ動かし、1から振り直した「順序」を返す。端では止まる
std::vector<int> moved_order(const std::vector<int>& order, int target, int step);

} // namespace af2
