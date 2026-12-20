#include "buttons.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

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
		log::warn(L"[AutoFill2] ボタン「%ls」：編集の関数が使えない", label);
		return false;
	}
	target.effect = edit->find_effect(object, effect);
	if (!target.effect) {
		log::warn(L"[AutoFill2] ボタン「%ls」：エフェクト\"%ls\"が見つからない", label, effect ? effect : L"(null)");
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
		log::info(L"[AutoFill2] ボタン「%ls」：線データ（\"%ls\"、%d バイト）を読んだ。線の数=%d", label, name, size, lines.count);
		return true;
	}
	// まだ一度も保存されていないときは大きさ0かもしれない（未確認）。そのときは設定名そのままで書く
	target.name = kDataNames[0];
	lines = ui::BridgeLines{};
	log::info(L"[AutoFill2] ボタン「%ls」：線データを読めなかった（空として扱う）", label);
	return true;
}

void write_lines(const wchar_t* label, EDIT_SECTION* edit, const Target& target, ui::BridgeLines& lines) {
	const bool ok = edit->set_effect_data_value(target.effect, target.name, &lines, sizeof(lines));
	if (ok) log::info(L"[AutoFill2] ボタン「%ls」：線データを書いた（\"%ls\"）。線の数=%d", label, target.name, lines.count);
	else log::warn(L"[AutoFill2] ボタン「%ls」：線データを書けなかった（\"%ls\"）", label, target.name);
}

} // namespace

void on_add_bridge_line(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	Target target;
	ui::BridgeLines lines;
	if (!read_lines(L"線を追加", edit, object, effect, target, lines)) return;
	if (lines.count >= ui::BridgeLines::kMaxLines) {
		log::warn(L"[AutoFill2] ボタン「線を追加」：線は%d本までです", ui::BridgeLines::kMaxLines);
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
		log::info(L"[AutoFill2] ボタン「線を削除」：消す線がない");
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
	int ok = 0, failed = 0;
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
			log::warn(L"[AutoFill2] プリセット：\"%ls\" を読めない", name);
			return;
		}
		if (edit->set_effect_item_value(effect, used, value.c_str())) ok++;
		else {
			failed++;
			log::warn(L"[AutoFill2] プリセット：\"%ls\" に書けない（今の値 \"%hs\"、書こうとした値 \"%hs\"）", used, cur, value.c_str());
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
			log::info(L"[AutoFill2] プリセット：トラックの今の値の形 \"%ls\" = \"%hs\"", used, cur);
		}
		// 小数点以下の桁数を今の値に合わせる（中間点つきの形は最初の値だけを見る）
		std::string c = cur;
		const size_t comma = c.find(',');
		if (comma != std::string::npos) c = c.substr(0, comma);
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
			log::info(L"[AutoFill2] プリセット：選択の今の値の形 \"%ls\" = \"%hs\"", used, cur);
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
			log::info(L"[AutoFill2] プリセット：チェックの今の値の形 \"%ls\" = \"%hs\"", used, cur);
		}
		put(item->name, value ? "1" : "0");
	}
	void color(FILTER_ITEM_COLOR* item, uint32_t rgb) {
		LPCWSTR used = item->name;
		const char* cur = read(item->name, used);
		if (!cur) {
			failed++;
			return;
		}
		if (!logged_color) {
			logged_color = true;
			log::info(L"[AutoFill2] プリセット：色の今の値の形 \"%ls\" = \"%hs\"", used, cur);
		}
		// 16進6桁（RRGGBB）のときだけ書く。ほかの形は分からないので書かない（未確認）
		const size_t len = std::strlen(cur);
		bool hex = len == 6;
		for (size_t i = 0; i < len && hex; i++) hex = std::isxdigit(static_cast<unsigned char>(cur[i])) != 0;
		if (!hex) {
			failed++;
			log::warn(L"[AutoFill2] プリセット：色の形が分からないので書かない（\"%hs\"）", cur);
			return;
		}
		char buf[16];
		std::snprintf(buf, sizeof(buf), "%06x", rgb & 0xffffffu);
		put(item->name, buf);
	}
};

} // namespace

void on_apply_preset(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	const auto& ui = ui::items();
	const int index = ui.preset->value;
	if (index <= 0 || index >= presets::count()) {
		log::info(L"[AutoFill2] プリセット：種類を選んでから「適用」を押してください");
		return;
	}
	if (!edit || !object || !edit->find_effect || !edit->get_effect_item_value || !edit->set_effect_item_value) {
		log::warn(L"[AutoFill2] プリセット：編集の関数が使えない");
		return;
	}
	Writer w{ edit, edit->find_effect(object, effect) };
	if (!w.effect) {
		log::warn(L"[AutoFill2] プリセット：エフェクト\"%ls\"が見つからない", effect ? effect : L"(null)");
		return;
	}
	const auto& p = presets::get(index);
	w.select(ui.fill_count, p.fill_count);
	w.track(ui.edge_blur, p.edge_blur);
	for (int k = 0; k < p.fill_count && k < ui::kMaxFills; k++) {
		const auto& f = p.fills[k];
		const auto& u = ui.fill[k];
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
		w.select(u.order, k + 1);
		w.select(u.blend, f.blend);
		w.track(u.opacity, f.opacity);
	}
	log::info(L"[AutoFill2] プリセット「%ls」を適用：書けた %d 個、書けなかった %d 個", p.name, w.ok, w.failed);
}

} // namespace af2::buttons
