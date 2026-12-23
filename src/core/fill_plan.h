// 描く塗りを減らす計画：見た目が変わらない塗りを、GPU に送る前に外す
#pragma once
#include <vector>

#include "core/fill.h"

namespace af2 {

// 見えて（A > 0）いて届いた所の、T と F の範囲
struct VisibleRange {
	float t_min = 0.0f, t_max = 0.0f;
	float f_min = 1.0f;		   // 届いた所の F の最小
	bool all_reached = false;  // 見えている所が全部届いた（1つも無ければ false）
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
