// 設定項目の定義の検査
// - 設定名（値を持つ項目・グループ・区切り）が重複しない
// - 非表示ルールの対象と条件が、実在する項目を指している（条件はチェックか選択だけ）
// - 同じグループ（または区切り）の中で、画面に出る名前が重複しない
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "plugin/items.h"
#include "plugin/presets.h"

namespace {

struct Head {
	LPCWSTR type;
	LPCWSTR name;
};

std::string utf8(const std::wstring& w) {
	std::string out;
	for (wchar_t c : w) {
		auto u = static_cast<uint32_t>(c);
		if (u < 0x80) {
			out += static_cast<char>(u);
		} else if (u < 0x800) {
			out += static_cast<char>(0xc0 | (u >> 6));
			out += static_cast<char>(0x80 | (u & 0x3f));
		} else if (u < 0x10000) {
			out += static_cast<char>(0xe0 | (u >> 12));
			out += static_cast<char>(0x80 | ((u >> 6) & 0x3f));
			out += static_cast<char>(0x80 | (u & 0x3f));
		} else {
			out += static_cast<char>(0xf0 | (u >> 18));
			out += static_cast<char>(0x80 | ((u >> 12) & 0x3f));
			out += static_cast<char>(0x80 | ((u >> 6) & 0x3f));
			out += static_cast<char>(0x80 | (u & 0x3f));
		}
	}
	return out;
}

std::wstring display_name(const std::wstring& name) {
	auto pos = name.rfind(L"::");
	return pos == std::wstring::npos ? name : name.substr(pos + 2);
}

int g_errors = 0;

void fail(const std::string& msg) {
	g_errors++;
	std::printf("NG %s\n", msg.c_str());
}

} // namespace

int main() {
	void** list = af2::ui::item_list();
	std::map<std::wstring, std::wstring> named;	 // 名前 → 種類
	std::set<std::wstring> conditions_ok;		 // 条件に使える項目（check / select）
	std::vector<const FILTER_ITEM_HIDE_RULE*> rules;
	std::map<std::wstring, int> type_count;
	std::set<std::wstring> scope_names;	 // 今のグループ・区切りの中の表示名
	std::wstring scope = L"(先頭)";
	int value_items = 0;
	std::set<std::wstring> group_names;

	auto add_name = [&](const std::wstring& name, const std::wstring& type) {
		if (named.count(name)) fail("設定名の重複: " + utf8(name));
		named[name] = type;
	};
	auto add_display = [&](const std::wstring& name) {
		auto d = display_name(name);
		if (scope_names.count(d)) fail("同じ所に同じ表示名: " + utf8(scope) + " / " + utf8(d));
		scope_names.insert(d);
	};

	for (int i = 0; list[i]; i++) {
		auto* h = static_cast<const Head*>(list[i]);
		std::wstring type = h->type;
		type_count[type]++;
		if (type == L"hiderule") {
			rules.push_back(static_cast<const FILTER_ITEM_HIDE_RULE*>(list[i]));
			continue;
		}
		std::wstring name = h->name ? h->name : L"";
		if (type == L"group" && name.empty()) {	 // グループの終端
			scope = L"(終端の後)";
			scope_names.clear();
			continue;
		}
		if (type == L"group" || type == L"separator") {
			add_name(name, type);
			if (type == L"group") group_names.insert(name);
			scope = name;
			scope_names.clear();
			continue;
		}
		if (type == L"button") {
			add_display(name);
			continue;
		}
		if (type == L"trackgroup") {
			fail("トラックグループは使わない（実機で起動時に落ちる）: " + utf8(name));
			continue;
		}
		add_name(name, type);
		if (type != L"data") add_display(name);
		value_items++;
		if (type == L"check" || type == L"select") conditions_ok.insert(name);
	}

	for (auto* r : rules) {
		std::wstring target = r->name;
		std::wstring cond = r->condition_name ? r->condition_name : L"";
		if (!named.count(target)) fail("非表示ルールの対象がない: " + utf8(target));
		// グループを隠すと中の項目が出たままになる（実機、未確認事項5）
		if (group_names.count(target))
			fail("グループを隠すルールは中の項目に付け直す: " + utf8(target));
		if (!conditions_ok.count(cond)) fail("非表示ルールの条件がチェックか選択でない: " + utf8(target) + " ← " + utf8(cond));
	}

	int total = af2::ui::item_count();
	std::printf("項目の総数 %d（値を持つ項目 %d、非表示ルール %zu）\n", total, value_items, rules.size());
	for (auto& [type, n] : type_count) std::printf("  %s: %d\n", utf8(type).c_str(), n);

	// 基本の項目（グループ「基本」の中で、初期状態で見える物）
	const auto& ui = af2::ui::items();
	if (ui.fill[0].mode->value != af2::ui::kFillOriginal) fail("塗り1の初期は元画像");
	if (!ui.bridge_auto->value) fail("自動ブリッジの初期はオン");
	if (ui.map_flow->value) fail("形に沿う流れの初期はオフ（先端が円く広がる）");
	for (int k = 0; k < af2::ui::kMaxFills; k++) {
		if (ui.fill[k].start->value != 15.0 * k) fail("塗りの開始の初期は 0, 15, 30, …");
		if (!ui.fill[k].keep_shape->value) fail("塗りの「形を保つ」の初期はオン");
	}
	if (ui.light_amount->value != 0.0) fail("先端の光の初期は「なし」");
	if (ui.gloss_clear->value != 0.0 || ui.gloss_refract->value != 0.0) fail("液体の透明度と屈折の初期は0");
	// プリセットが書かない物に戻す値（Look の初期値）は、項目の初期値と同じ
	const af2::presets::Look look;
#define SAME(name) \
	if (static_cast<double>(ui.name->value) != static_cast<double>(look.name)) fail("Look の初期値と項目の初期値：" #name)
	SAME(wobble_amount); SAME(wobble_size); SAME(wobble_speed); SAME(tip_width); SAME(tip_size); SAME(tip_angle); SAME(tip_pattern);
	SAME(outline_first); SAME(outline_width); SAME(outline_inner); SAME(loop); SAME(loop_period); SAME(line_width); SAME(line_glow); SAME(line_opacity);
	SAME(warp_amount); SAME(warp_width); SAME(warp_size); SAME(warp_speed); SAME(water_amount); SAME(water_bleed); SAME(water_pool); SAME(water_mottle);
	SAME(water_size); SAME(gloss_amount); SAME(gloss_round); SAME(gloss_angle); SAME(gloss_shine); SAME(gloss_clear); SAME(gloss_refract);
	SAME(light_amount); SAME(light_width); SAME(light_tail); SAME(light_spread); SAME(light_spill); SAME(light_front); SAME(light_tint); SAME(light_spark);
	SAME(light_spark_size); SAME(light_spark_speed); SAME(light_streak); SAME(light_streak_length); SAME(light_streak_angle); SAME(light_streak_lines);
	SAME(stroke_width); SAME(stroke_gap); SAME(stroke_angle); SAME(stroke_rough); SAME(stroke_grain); SAME(stroke_settle); SAME(shard_size);
	SAME(shard_width); SAME(shard_distance); SAME(shard_spin); SAME(shard_vary); SAME(shard_shape); SAME(shard_motion); SAME(grain_amount);
	SAME(grain_size); SAME(grain_distance); SAME(grain_fall); SAME(grain_life); SAME(grain_spread); SAME(grain_kind); SAME(grain_tint);
#undef SAME
	if (ui.stroke_on->value || look.stroke) fail("手描きの初期はオフ");
	// 「初期値に戻す」：グループごとに1つ（プリセット以外）。中の値は項目を作ったときの値
	int resets = 0;
	for (int i = 0; i < af2::ui::kMaxResetGroups; i++)
		if (af2::ui::reset_group(i)) resets++;
	if (type_count[L"button"] != 5 + (resets - 1)) fail("初期値に戻すボタンの数");	 // 適用・線の2つ・重ねる順の2つ
	// グループの順：プリセット（ボタンなし）→ 全体 → 基本 → …
	auto group_name = [](int i) {
		const auto* g = af2::ui::reset_group(i);
		return g ? std::wstring(g->name) : std::wstring();
	};
	if (group_name(0) != L"プリセット" || group_name(1) != L"全体" || group_name(2) != L"基本") fail("グループの順");
	const auto* g_basic = af2::ui::reset_group(2);
	if (!g_basic || g_basic->items.size() < 20) fail("基本の初期値の表");
	if (ui.fill[0].gradient->num != 2) fail("グラデーションの初期は2色");

	std::printf("%s（%d件の問題）\n", g_errors == 0 ? "OK" : "NG", g_errors);
	return g_errors == 0 ? 0 : 1;
}
