#include "core/fill_plan.h"

#include <algorithm>
#include <cstddef>

namespace af2 {

namespace {

// 形の外に出ることがある（出ない塗りだけなら、形の中を覆えば全部隠れる）
bool spreads(const PlanFill& f) { return !f.keep_shape && (f.grow > 0.0 || f.blur > 0.0 || f.displace > 0.0); }
// 届かない所に色を運ぶことがある
bool moves(const PlanFill& f) { return f.blur > 0.0 || f.displace > 0.0; }
// 届いた所を全部、不透明に塗る（下に何があっても見えない）。
// 形を保たない拡大は除く：縁の薄い画素（A < 0.5）は「形の外」として、拡大の量で薄く塗られることがある
bool covers(const PlanFill& f) {
	const bool whole = f.grow == 0.0 || (f.grow > 0.0 && f.keep_shape);
	return f.blend == Blend::Normal && f.opacity >= 1.0f && f.opaque && f.full && whole && !moves(f);
}

} // namespace

bool bands_full(const std::vector<Band>& bands, const VisibleRange& r, double soft) {
	constexpr double kSlack = 0.5;	// T を GPU に渡すときの丸めの分（px）
	for (const auto& b : bands) {
		if (b.t_end > -1e29f) continue;	 // 後ろがある帯
		if (b.t_start >= 1e29f) return true;  // 進行度100%
		if ((static_cast<double>(b.t_start) - r.t_max) * r.f_min >= soft + kSlack) return true;
	}
	return false;
}

FillPlan plan_fills(const std::vector<PlanFill>& fills, bool all_reached) {
	std::vector<const PlanFill*> kept;
	for (const auto& f : fills) {
		// 始まっていない塗りは何も描かない。ステンシルだけは、始まっていなくても下を消す
		if (!f.started && f.blend != Blend::Stencil) continue;
		// 下に何も無いシルエット・ステンシルは、結果も何も無い
		if (kept.empty() && (f.blend == Blend::Silhouette || f.blend == Blend::Stencil)) continue;
		// 全部を不透明に覆う塗りの下は見えない
		if (covers(f)) {
			const bool hidden = std::all_of(kept.begin(), kept.end(), [&](const PlanFill* g) { return !spreads(*g) && (all_reached || !moves(*g)); });
			if (hidden) kept.clear();
		}
		kept.push_back(&f);
	}
	FillPlan plan;
	for (const auto* f : kept) plan.draw.push_back(f->index);
	plan.source_only = all_reached && kept.size() == 1 && kept[0]->original && covers(*kept[0]) && !spreads(*kept[0]);
	return plan;
}

std::vector<int> moved_order(const std::vector<int>& order, int target, int step) {
	const int n = static_cast<int>(order.size());
	std::vector<int> at;  // 下から順の、塗りの番号
	for (int k = 0; k < n; k++) at.push_back(k);
	std::stable_sort(at.begin(), at.end(), [&](int a, int b) { return order[static_cast<size_t>(a)] < order[static_cast<size_t>(b)]; });
	const auto it = std::find(at.begin(), at.end(), target);
	if (it != at.end()) {
		const int from = static_cast<int>(it - at.begin());
		const int to = std::clamp(from + step, 0, n - 1);
		at.erase(it);
		at.insert(at.begin() + to, target);
	}
	std::vector<int> out(order.size());
	for (int i = 0; i < n; i++) out[static_cast<size_t>(at[static_cast<size_t>(i)])] = i + 1;
	return out;
}

} // namespace af2
