#include "buttons.h"

#include <algorithm>
#include <array>
#include <utility>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#include "core/fill_plan.h"
#include "items.h"
#include "log.h"
#include "presets.h"

namespace af2::buttons {

namespace {

// 線データの設定名。エイリアスファイルのキーの名称が「設定名そのまま」か「最後の::のあと」かは未確認（docs/05 #19）。
// まず設定名そのままで読み、読めなければ短い名前を試す。読めた方をログに出す
constexpr LPCWSTR kDataNames[] = { L"ブリッジ::線データ", L"線データ" };

struct Target {
	EFFECT_HANDLE effect = nullptr;
	LPCWSTR name = nullptr;
};

// 押されたエフェクトと線データを読む。読めなければ false
bool read_lines(const wchar_t* label, EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, Target& target, ui::BridgeLines& lines) {
	if (!edit || !object || !edit->find_effect || !edit->get_effect_data_value || !edit->set_effect_data_value) {
		log::warn(L"ボタン「%ls」：編集の関数が使えない", label);
		return false;
	}
	target.effect = edit->find_effect(object, effect);
	if (!target.effect) {
		log::warn(L"ボタン「%ls」：エフェクト\"%ls\"が見つからない", label, effect ? effect : L"(null)");
		return false;
	}
	for (LPCWSTR name : kDataNames) {
		const int size = edit->get_effect_data_value(target.effect, name, nullptr, 0);
		if (size <= 0) continue;
		target.name = name;
		lines = ui::BridgeLines{};
		if (size >= static_cast<int>(sizeof(ui::BridgeLines))) {
			edit->get_effect_data_value(target.effect, name, &lines, sizeof(lines));
			lines.count = std::clamp(lines.count, 0, ui::BridgeLines::kMaxLines);
		}
		log::verbose(L"ボタン「%ls」：線データ（\"%ls\"、%d バイト）を読んだ。線の数=%d", label, name, size, lines.count);
		return true;
	}
	// まだ一度も保存されていないときは大きさ0かもしれない（未確認）。そのときは設定名そのままで書く
	target.name = kDataNames[0];
	lines = ui::BridgeLines{};
	log::verbose(L"ボタン「%ls」：線データを読めなかった（空として扱う）", label);
	return true;
}

void write_lines(const wchar_t* label, EDIT_SECTION* edit, const Target& target, ui::BridgeLines& lines) {
	const bool ok = edit->set_effect_data_value(target.effect, target.name, &lines, sizeof(lines));
	if (ok) log::verbose(L"ボタン「%ls」：線データを書いた（\"%ls\"）。線の数=%d", label, target.name, lines.count);
	else log::warn(L"ボタン「%ls」：線データを書けなかった（\"%ls\"）", label, target.name);
}

} // namespace

void on_add_bridge_line(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	Target target;
	ui::BridgeLines lines;
	if (!read_lines(L"線を追加", edit, object, effect, target, lines)) return;
	if (lines.count >= ui::BridgeLines::kMaxLines) {
		log::warn(L"ボタン「線を追加」：線は%d本までです", ui::BridgeLines::kMaxLines);
		return;
	}
	// 画像の中央付近に横向きの線。重ならないよう、本数に応じて少し下へずらす
	const float y = static_cast<float>((lines.count % 8) * 20);
	lines.lines[lines.count] = ui::BridgeLines::Line{ -50.0f, y, 50.0f, y };
	lines.count++;
	write_lines(L"線を追加", edit, target, lines);
}

void on_remove_bridge_line(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	Target target;
	ui::BridgeLines lines;
	if (!read_lines(L"線を削除", edit, object, effect, target, lines)) return;
	if (lines.count <= 0) {
		log::info(L"ボタン「線を削除」：消す線がない");
		return;
	}
	lines.count--;
	lines.lines[lines.count] = ui::BridgeLines::Line{};
	write_lines(L"線を削除", edit, target, lines);
}

namespace {

// wchar_t の文字列を UTF-8 に（Windows では UTF-16）
std::string to_utf8(const wchar_t* w) {
	std::string out;
	for (const wchar_t* p = w; *p; p++) {
		uint32_t c = static_cast<uint32_t>(*p);
		if (c >= 0xd800 && c < 0xdc00 && p[1]) {  // サロゲートペア
			c = 0x10000 + ((c - 0xd800) << 10) + (static_cast<uint32_t>(p[1]) - 0xdc00);
			p++;
		}
		if (c < 0x80) out += static_cast<char>(c);
		else if (c < 0x800) {
			out += static_cast<char>(0xc0 | (c >> 6));
			out += static_cast<char>(0x80 | (c & 0x3f));
		} else if (c < 0x10000) {
			out += static_cast<char>(0xe0 | (c >> 12));
			out += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
			out += static_cast<char>(0x80 | (c & 0x3f));
		} else {
			out += static_cast<char>(0xf0 | (c >> 18));
			out += static_cast<char>(0x80 | ((c >> 12) & 0x3f));
			out += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
			out += static_cast<char>(0x80 | (c & 0x3f));
		}
	}
	return out;
}

// 設定値の文字列の形式は「エイリアスファイルの設定値と同じ」とだけヘッダーにある（docs/05 #24）。
// そこで今の値を読み、その形に合わせて書く。読めた形はログに出す
struct Writer {
	EDIT_SECTION* edit;
	EFFECT_HANDLE effect;
	int ok = 0, failed = 0, skipped = 0;
	bool logged_track = false, logged_select = false, logged_color = false, logged_check = false;

	// 項目名（設定名そのまま → 最後の::のあと）で今の値を読む
	const char* read(LPCWSTR name, LPCWSTR& used) {
		used = name;
		if (const char* v = edit->get_effect_item_value(effect, name)) return v;
		const wchar_t* p = std::wcsstr(name, L"::");
		const wchar_t* last = nullptr;
		while (p) {
			last = p;
			p = std::wcsstr(p + 2, L"::");
		}
		if (last) {
			used = last + 2;
			if (const char* v = edit->get_effect_item_value(effect, used)) return v;
		}
		return nullptr;
	}
	void put(LPCWSTR name, const std::string& value) {
		LPCWSTR used = name;
		const char* cur = read(name, used);
		if (!cur) {
			failed++;
			log::warn(L"プリセット：\"%ls\" を読めない", name);
			return;
		}
		if (edit->set_effect_item_value(effect, used, value.c_str())) ok++;
		else {
			failed++;
			log::warn(L"プリセット：\"%ls\" に書けない（今の値 \"%hs\"、書こうとした値 \"%hs\"）", used, cur, value.c_str());
		}
	}
	void track(FILTER_ITEM_TRACK* item, double value) {
		LPCWSTR used = item->name;
		const char* cur = read(item->name, used);
		if (!cur) {
			failed++;
			return;
		}
		if (!logged_track) {
			logged_track = true;
			log::verbose(L"プリセット：トラックの今の値の形 \"%ls\" = \"%hs\"", used, cur);
		}
		// 中間点や移動のあるトラック（値に , が入る）は書かない。数字1つを書いた瞬間に本体が落ちた（実機。docs/05 #25）
		std::string c = cur;
		if (c.find(',') != std::string::npos) {
			skipped++;
			log::warn(L"プリセット：\"%ls\" は中間点や移動があるので書かない（今の値 \"%hs\"）", used, cur);
			return;
		}
		const size_t dot = c.find('.');
		const int digits = dot == std::string::npos ? 0 : static_cast<int>(c.size() - dot - 1);
		char buf[64];
		std::snprintf(buf, sizeof(buf), "%.*f", std::clamp(digits, 0, 6), value);
		put(item->name, buf);
	}
	void select(FILTER_ITEM_SELECT* item, int value) {
		LPCWSTR used = item->name;
		const char* cur = read(item->name, used);
		if (!cur) {
			failed++;
			return;
		}
		if (!logged_select) {
			logged_select = true;
			log::verbose(L"プリセット：選択の今の値の形 \"%ls\" = \"%hs\"", used, cur);
		}
		// 数字なら値を、そうでなければ選択肢の名前を書く
		bool number = *cur != 0;
		for (const char* p = cur; *p; p++) number = number && ((*p >= '0' && *p <= '9') || *p == '-');
		if (number) {
			put(item->name, std::to_string(value));
			return;
		}
		for (auto* l = item->list; l && l->name; l++) {
			if (l->value != value) continue;
			put(item->name, to_utf8(l->name));
			return;
		}
		failed++;
	}
	void check(FILTER_ITEM_CHECK* item, bool value) {
		LPCWSTR used = item->name;
		const char* cur = read(item->name, used);
		if (!cur) {
			failed++;
			return;
		}
		if (!logged_check) {
			logged_check = true;
			log::verbose(L"プリセット：チェックの今の値の形 \"%ls\" = \"%hs\"", used, cur);
		}
		put(item->name, value ? "1" : "0");
	}
	void color(FILTER_ITEM_COLOR* item, uint32_t rgb, uint8_t alpha = 255) {
		LPCWSTR used = item->name;
		const char* cur = read(item->name, used);
		if (!cur) {
			failed++;
			return;
		}
		if (!logged_color) {
			logged_color = true;
			log::verbose(L"プリセット：色の今の値の形 \"%ls\" = \"%hs\"", used, cur);
		}
		// 16進6桁（RRGGBB）のときだけ書く。ほかの形は分からないので書かない（未確認）
		const size_t len = std::strlen(cur);
		bool hex = len == 6 || len == 8;
		for (size_t i = 0; i < len && hex; i++) hex = std::isxdigit(static_cast<unsigned char>(cur[i])) != 0;
		// 8桁（アルファつき）は並び順が分からないので、不透明な白（ffffffff、順序によらない）のときだけ書く（未確認）
		if (!hex || (len == 8 && ((rgb & 0xffffffu) != 0xffffffu || alpha != 255))) {
			failed++;
			log::warn(L"プリセット：色の形が分からないので書かない（\"%hs\"）", cur);
			return;
		}
		char buf[16];
		if (len == 8) std::snprintf(buf, sizeof(buf), "ffffffff");
		else std::snprintf(buf, sizeof(buf), "%06x", rgb & 0xffffffu);
		put(item->name, buf);
	}
};

} // namespace

void on_apply_preset(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	const auto& ui = ui::items();
	const int index = ui.preset->value;
	if (index <= 0 || index >= presets::count()) {
		log::info(L"プリセット：種類を選んでから「適用」を押してください");
		return;
	}
	if (!edit || !object || !edit->find_effect || !edit->get_effect_item_value || !edit->set_effect_item_value) {
		log::warn(L"プリセット：編集の関数が使えない");
		return;
	}
	Writer w{ edit, edit->find_effect(object, effect) };
	if (!w.effect) {
		log::warn(L"プリセット：エフェクト\"%ls\"が見つからない", effect ? effect : L"(null)");
		return;
	}
	const auto& p = presets::get(index);
	w.select(ui.fill_count, p.fill_count);
	w.track(ui.edge_blur, p.edge_blur);
	for (int k = 0; k < p.fill_count && k < ui::kMaxFills; k++) {
		const auto& f = p.fills[k];
		const auto& u = ui.fill[k];
		w.check(u.on, true);
		w.select(u.mode, f.mode);
		if (f.mode == ui::kFillColor) w.color(u.color, f.color);
		w.track(u.duration, f.duration);
		w.track(u.start, f.start);
		w.track(u.end, f.end);
		w.track(u.repeat, f.repeat);
		w.track(u.grow, f.grow);
		w.track(u.blur, f.blur);
		w.track(u.displace, f.displace);
		w.track(u.displace_size, f.displace_size);
		w.check(u.keep_shape, f.keep_shape);
		w.select(u.order, k + 1);
		w.select(u.blend, f.blend);
		w.track(u.opacity, f.opacity);
	}
	// 塗り以外の見た目（S10〜S16）。プリセットで使わない物は初期値に戻す
	const auto& l = p.look;
	w.track(ui.wobble_amount, l.wobble_amount);
	w.track(ui.wobble_size, l.wobble_size);
	w.track(ui.wobble_speed, l.wobble_speed);
	w.track(ui.tip_width, l.tip_width);
	w.track(ui.tip_size, l.tip_size);
	w.track(ui.tip_angle, l.tip_angle);
	w.select(ui.tip_pattern, l.tip_pattern);
	w.check(ui.outline_first, l.outline_first);
	w.track(ui.outline_width, l.outline_width);
	w.track(ui.outline_inner, l.outline_inner);
	w.select(ui.loop, l.loop);
	w.track(ui.loop_period, l.loop_period);
	w.track(ui.line_width, l.line_width);
	w.color(ui.line_color, l.line_color);
	w.track(ui.line_glow, l.line_glow);
	w.track(ui.line_opacity, l.line_opacity);
	w.track(ui.warp_amount, l.warp_amount);
	w.track(ui.warp_width, l.warp_width);
	w.track(ui.warp_size, l.warp_size);
	w.track(ui.warp_speed, l.warp_speed);
	w.track(ui.water_amount, l.water_amount);
	w.track(ui.water_bleed, l.water_bleed);
	w.track(ui.water_pool, l.water_pool);
	w.track(ui.water_mottle, l.water_mottle);
	w.track(ui.water_size, l.water_size);
	w.track(ui.gloss_amount, l.gloss_amount);
	w.track(ui.gloss_round, l.gloss_round);
	w.track(ui.gloss_angle, l.gloss_angle);
	w.track(ui.gloss_shine, l.gloss_shine);
	w.track(ui.gloss_clear, l.gloss_clear);
	w.track(ui.gloss_refract, l.gloss_refract);
	w.track(ui.light_amount, l.light_amount);
	w.select(ui.light_front, l.light_front);
	w.color(ui.light_core, l.light_core);
	w.select(ui.light_tint, l.light_tint);
	w.color(ui.light_color, l.light_color);
	w.track(ui.light_width, l.light_width);
	w.track(ui.light_tail, l.light_tail);
	w.track(ui.light_spread, l.light_spread);
	w.track(ui.light_spill, l.light_spill);
	w.track(ui.light_spark, l.light_spark);
	w.track(ui.light_spark_size, l.light_spark_size);
	w.track(ui.light_spark_speed, l.light_spark_speed);
	w.track(ui.light_streak, l.light_streak);
	w.track(ui.light_streak_length, l.light_streak_length);
	w.track(ui.light_streak_angle, l.light_streak_angle);
	w.select(ui.light_streak_lines, l.light_streak_lines);
	w.check(ui.stroke_on, l.stroke);
	w.track(ui.stroke_width, l.stroke_width);
	w.track(ui.stroke_gap, l.stroke_gap);
	w.track(ui.stroke_angle, l.stroke_angle);
	w.track(ui.stroke_rough, l.stroke_rough);
	w.track(ui.stroke_grain, l.stroke_grain);
	w.check(ui.stroke_settle, l.stroke_settle);
	w.track(ui.shard_size, l.shard_size);
	w.select(ui.shard_shape, l.shard_shape);
	w.select(ui.shard_motion, l.shard_motion);
	w.track(ui.shard_width, l.shard_width);
	w.track(ui.shard_distance, l.shard_distance);
	w.track(ui.shard_spin, l.shard_spin);
	w.track(ui.shard_vary, l.shard_vary);
	w.track(ui.grain_amount, l.grain_amount);
	w.select(ui.grain_kind, l.grain_kind);
	w.track(ui.grain_size, l.grain_size);
	w.track(ui.grain_distance, l.grain_distance);
	w.track(ui.grain_fall, l.grain_fall);
	w.track(ui.grain_life, l.grain_life);
	w.track(ui.grain_spread, l.grain_spread);
	w.select(ui.grain_tint, l.grain_tint);
	w.select(ui.exit_kind, l.exit_kind);
	w.track(ui.exit_length, l.exit_length);
	w.select(ui.exit_ease, l.exit_ease);
	w.track(ui.exit_power, l.exit_power);
	log::info(L"プリセット「%ls」を適用：書けた %d 個、書けなかった %d 個、中間点・移動があるので書かなかった %d 個", p.name, w.ok,
			  w.failed, w.skipped);
}

namespace {

// 選んだ塗りを、重ねる順で step 個ずらす（+1 = 上、−1 = 下）
void move_fill(int step, EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect) {
	const auto& ui = ui::items();
	const int count = std::clamp(ui.fill_count->value, 1, ui::kMaxFills);
	const int target = ui.move_fill->value - 1;
	if (target < 0 || target >= count) {
		log::info(L"重ねる順：塗り%dは使っていない（塗りの数=%d）", target + 1, count);
		return;
	}
	if (!edit || !object || !edit->find_effect || !edit->get_effect_item_value || !edit->set_effect_item_value) {
		log::warn(L"重ねる順：編集の関数が使えない");
		return;
	}
	Writer w{ edit, edit->find_effect(object, effect) };
	if (!w.effect) {
		log::warn(L"重ねる順：エフェクト\"%ls\"が見つからない", effect ? effect : L"(null)");
		return;
	}
	std::vector<int> order;
	for (int k = 0; k < count; k++) order.push_back(ui.fill[k].order->value);
	const std::vector<int> next = moved_order(order, target, step);
	// 変わった物だけ書く
	for (int k = 0; k < count; k++)
		if (next[static_cast<size_t>(k)] != order[static_cast<size_t>(k)]) w.select(ui.fill[k].order, next[static_cast<size_t>(k)]);
	log::info(L"重ねる順：塗り%dは下から%d番目（書けた %d 個、書けなかった %d 個）", target + 1, next[static_cast<size_t>(target)], w.ok, w.failed);
}

} // namespace

void on_fill_up(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) { move_fill(1, edit, object, effect); }
void on_fill_down(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) { move_fill(-1, edit, object, effect); }

namespace {

void do_reset(int index, EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect) {
	const ui::ResetGroup* g = ui::reset_group(index);
	if (!g) return;
	if (!edit || !object || !edit->find_effect || !edit->get_effect_item_value || !edit->set_effect_item_value) {
		log::warn(L"初期値に戻す：編集の関数が使えない");
		return;
	}
	Writer w{ edit, edit->find_effect(object, effect) };
	if (!w.effect) {
		log::warn(L"初期値に戻す：エフェクト\"%ls\"が見つからない", effect ? effect : L"(null)");
		return;
	}
	int skipped = 0;
	for (const auto& r : g->items) {
		switch (r.kind) {
			case ui::ResetItem::kTrack: w.track(static_cast<FILTER_ITEM_TRACK*>(r.item), r.number); break;
			case ui::ResetItem::kSelect: w.select(static_cast<FILTER_ITEM_SELECT*>(r.item), static_cast<int>(r.number)); break;
			case ui::ResetItem::kCheck: w.check(static_cast<FILTER_ITEM_CHECK*>(r.item), r.number != 0.0); break;
			case ui::ResetItem::kColor: w.color(static_cast<FILTER_ITEM_COLOR*>(r.item), r.color, r.alpha); break;
			case ui::ResetItem::kColorList: {
				// 色リストの値の形は未確認なので書かない。今の値の形だけログに出す
				auto* item = static_cast<FILTER_ITEM_COLOR_LIST<ui::kGradientColors>*>(r.item);
				LPCWSTR used = item->name;
				const char* cur = w.read(item->name, used);
				log::info(L"初期値に戻す：グラデーションは戻さない（今の値の形 \"%ls\" = \"%hs\"）", used, cur ? cur : "(読めない)");
				skipped++;
				break;
			}
			case ui::ResetItem::kData: {
				// 線ブリッジの線を全部消す
				Target target;
				ui::BridgeLines lines;
				if (read_lines(L"初期値に戻す", edit, object, effect, target, lines)) {
					ui::BridgeLines empty;
					write_lines(L"初期値に戻す", edit, target, empty);
				}
				break;
			}
		}
	}
	log::info(L"「%ls」を初期値に戻した：書けた %d 個、書けなかった %d 個、戻さない %d 個（中間点・移動のあるトラック %d 個を含む）", g->name, w.ok, w.failed, skipped + w.skipped, w.skipped);
}

template <int N>
void on_reset(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	do_reset(N, edit, object, effect);
}

template <int... I>
constexpr std::array<ButtonCallback, sizeof...(I)> make_resets(std::integer_sequence<int, I...>) {
	return { &on_reset<I>... };
}

constexpr auto kResets = make_resets(std::make_integer_sequence<int, ui::kMaxResetGroups>{});

} // namespace

ButtonCallback reset_callback(int index) {
	return index >= 0 && index < ui::kMaxResetGroups ? kResets[static_cast<size_t>(index)] : nullptr;
}

} // namespace af2::buttons
