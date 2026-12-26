#include "items.h"

#include <algorithm>
#include <deque>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "buttons.h"
#include "presets.h"

namespace af2::ui {

namespace {

using Op = FILTER_ITEM_HIDE_RULE::OPERATOR;

// 選択肢（FILTER_ITEM_SELECT は非constのポインタを取るので静的な配列にする）
FILTER_ITEM_SELECT::ITEM g_drive_list[] = { { L"速度", kDriveSpeed }, { L"進行度", kDriveProgress }, { L"時間", kDriveTime }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_ease_list[] = {
	{ L"直線", kEaseLinear }, { L"加速", kEaseIn }, { L"減速", kEaseOut }, { L"加速して減速", kEaseInOut }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_part_order_list[] = {
	{ L"左から", kPartLeft },	   { L"右から", kPartRight },	  { L"上から", kPartTop },	   { L"下から", kPartBottom },	 { L"中央から", kPartCenter },
	{ L"外側から", kPartOutside }, { L"大きい順", kPartLarge }, { L"小さい順", kPartSmall },
	{ L"明るい順", kPartBright }, { L"暗い順", kPartDark },		{ L"ランダム", kPartRandom }, { nullptr, 0 } };
// S16
FILTER_ITEM_SELECT::ITEM g_exit_list[] = { { L"なし", kExitNone }, { L"通った順に消える", kExitFollow }, { L"巻き戻す", kExitRewind }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_part_split_list[] = {
	{ L"離れた部分", kSplitApart }, { L"色の境目", kSplitColor }, { L"同じ色を一緒に", kSplitSameColor }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_source_list[] = {
	{ L"点", kSourcePoints }, { L"ノイズ", kSourceNoise }, { L"レイヤー", kSourceLayer },
	{ L"辺", kSourceEdge },	  { L"明るさ", kSourceBrightness }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_count_list[] = { { L"1", 1 }, { L"2", 2 }, { L"3", 3 }, { L"4", 4 }, { L"5", 5 }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_view_list[] = { { L"結果", kViewResult },
										   { L"始点", kViewSeeds },
										   { L"速度マップ", kViewSpeedMap },
										   { L"境界とブリッジ", kViewBorders },
										   { L"到達時間", kViewArrival },
										   { nullptr, 0 } };
// レイヤーの値の取り方（S9で赤・緑・青・彩度を足した）。3つの項目で同じ並び
#define AF2_CHANNELS                                                                                                       \
	{ L"アルファ", kChannelAlpha }, { L"輝度", kChannelLuma }, { L"赤", kChannelRed }, { L"緑", kChannelGreen },               \
		{ L"青", kChannelBlue }, { L"彩度", kChannelSaturation }, { nullptr, 0 }
FILTER_ITEM_SELECT::ITEM g_source_channel_list[] = { AF2_CHANNELS };
FILTER_ITEM_SELECT::ITEM g_map_channel_list[] = { AF2_CHANNELS };
FILTER_ITEM_SELECT::ITEM g_bridge_channel_list[] = { AF2_CHANNELS };
#undef AF2_CHANNELS
// 元画像の明るさ・色（アルファは形そのものなので入れない）
FILTER_ITEM_SELECT::ITEM g_value_channel_list[] = { { L"輝度", kChannelLuma }, { L"赤", kChannelRed },		{ L"緑", kChannelGreen },
													{ L"青", kChannelBlue },	 { L"彩度", kChannelSaturation }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_map_image_channel_list[] = { { L"輝度", kChannelLuma }, { L"赤", kChannelRed },	   { L"緑", kChannelGreen },
														{ L"青", kChannelBlue },	 { L"彩度", kChannelSaturation }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_edge_kind_list[] = { { L"一方向", kEdgeDirection }, { L"外周", kEdgeOutline }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_wall_list[] = { { L"なし", kWallNone }, { L"暗い線", kWallDark }, { L"明るい線", kWallBright }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_char_order_list[] = { { L"前から", kOrderForward },	 { L"後ろから", kOrderBackward }, { L"ランダム", kOrderRandom },
												 { L"中央から", kOrderFromCenter }, { L"外側から", kOrderFromOutside }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_output_list[] = {
	{ L"結果", kOutputResult }, { L"マスク", kOutputMask }, { L"マスク（黒地）", kOutputMaskBlack }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_loop_list[] = { { L"なし", kLoopNone }, { L"繰り返し", kLoopRepeat }, { L"往復", kLoopPingPong }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_tip_pattern_list[] = { { L"網点", kTipDots }, { L"ディザ", kTipDither }, { L"線", kTipLines }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_outline_list[] = { { L"アルファ", kOutlineAlpha }, { L"エッジ検出", kOutlineEdges }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_fill_mode_list[] = {
	{ L"元画像", kFillOriginal }, { L"単色", kFillColor }, { L"グラデーション", kFillGradient }, { L"レイヤー", kFillLayer }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_mapping_list[] = { { L"軌跡", kMapTrail }, { L"到達順", kMapAge }, { L"フィット", kMapFit }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_space_list[] = { { L"RGB", kSpaceRgb },	   { L"リニアRGB", kSpaceLinear }, { L"OKLab", kSpaceOkLab },
											{ L"OKLCH", kSpaceOkLch }, { L"HSV", kSpaceHsv },		   { L"HSV（遠回り）", kSpaceHsvLong }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_blend_list[] = { { L"通常", kBlendNormal },
											{ L"加算", kBlendAdd },
											{ L"減算", kBlendSub },
											{ L"乗算", kBlendMul },
											{ L"スクリーン", kBlendScreen },
											{ L"オーバーレイ", kBlendOverlay },
											{ L"比較(明)", kBlendLighten },
											{ L"比較(暗)", kBlendDarken },
											{ L"差分", kBlendDiff },
											{ L"シルエット", kBlendSilhouette },
											{ L"ステンシル", kBlendStencil },
											{ nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_front_list[] = { { L"いちばん前", kFrontNow }, { L"全部の塗り", kFrontAll }, { L"塗り1", kFrontFill1 }, { L"塗り2", kFrontFill1 + 1 },
											{ L"塗り3", kFrontFill1 + 2 }, { L"塗り4", kFrontFill1 + 3 }, { L"塗り5", kFrontFill1 + 4 }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_tint_list[] = { { L"選んだ色", kTintColor }, { L"塗りの色", kTintFill }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_streak_list[] = { { L"2", 1 }, { L"4", 2 }, { L"6", 3 }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_back_list[] = { { L"後ろの画面", kBackScreen }, { L"透かすだけ", kBackNone }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_composite_list[] = {
	{ L"なし", kCompositeNone }, { L"元画像", kCompositeInput }, { L"速度マップ", kCompositeSpeedMap }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_resolution_list[] = { { L"1/2", kResHalf }, { L"等倍", kResFull }, { L"2倍", kResDouble }, { nullptr, 0 } };
// S15
FILTER_ITEM_SELECT::ITEM g_place_list[] = { { L"中心を合わせる", kPlaceCenter }, { L"画面の位置のまま", kPlaceScreen }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_switch_base_list[] = { { L"塗られた所から消す", kSwitchErase }, { L"そのまま残す", kSwitchKeep }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_shard_shape_list[] = {
	{ L"割れ目", kShardCrack }, { L"六角形", kShardHex }, { L"四角", kShardSquare }, { L"三角", kShardTriangle }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_shard_motion_list[] = { { L"その場で開く", kShardOpen }, { L"飛んでくる", kShardFly }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_grain_kind_list[] = { { L"しずく", kGrainDrop }, { L"火花", kGrainSpark }, { L"紙ふぶき", kGrainPaper }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_grain_tint_list[] = { { L"塗りの色", kGrainFill }, { L"選んだ色", kGrainColor }, { L"色とりどり", kGrainMix }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_move_fill_list[] = { { L"塗り1", 1 }, { L"塗り2", 2 }, { L"塗り3", 3 }, { L"塗り4", 4 }, { L"塗り5", 5 }, { nullptr, 0 } };
FILTER_ITEM_SELECT::ITEM g_preset_list[64] = {};  // presets.cpp の表から作る

constexpr double kPosRange = 10000.0;
constexpr double kAngleRange = 36000.0;
constexpr double kSeedMax = 99999.0;

// 項目を作って並べる。名前の文字列と項目は最後まで解放しない（プラグインの寿命と同じ）
class Builder {
public:
	LPCWSTR name(std::wstring s) {
		names_.push_back(std::move(s));
		return names_.back().c_str();
	}

	template <typename T, typename... Args>
	T* add(Args&&... args) {
		auto* p = new T(std::forward<Args>(args)...);
		list_.push_back(p);
		record(p);
		return p;
	}

	// グループの最後に「初期値に戻す」ボタンを置く（今のグループの項目を作ったときの値に戻す）
	void reset_button() {
		if (resets_.empty() || static_cast<int>(resets_.size()) > kMaxResetGroups) return;
		const int index = static_cast<int>(resets_.size()) - 1;
		LPCWSTR n = name(std::wstring(resets_.back().name) + L"::初期値に戻す");
		list_.push_back(new FILTER_ITEM_BUTTON(n, buttons::reset_callback(index)));
	}
	const std::deque<ResetGroup>& resets() const { return resets_; }

	FILTER_ITEM_TRACK* track(LPCWSTR n, double value, double s, double e, double step, LPCWSTR zero_display = nullptr) {
		return add<FILTER_ITEM_TRACK>(n, value, s, e, step, zero_display);
	}

	template <typename T>
	void record(T* p) {
		if constexpr (std::is_same_v<T, FILTER_ITEM_GROUP>) {
			resets_.push_back(ResetGroup{ p->name, {} });
			return;
		}
		if (resets_.empty()) return;
		auto& items = resets_.back().items;
		if constexpr (std::is_same_v<T, FILTER_ITEM_TRACK>) items.push_back(ResetItem{ ResetItem::kTrack, p, p->value });
		else if constexpr (std::is_same_v<T, FILTER_ITEM_SELECT>) items.push_back(ResetItem{ ResetItem::kSelect, p, static_cast<double>(p->value) });
		else if constexpr (std::is_same_v<T, FILTER_ITEM_CHECK>) items.push_back(ResetItem{ ResetItem::kCheck, p, p->value ? 1.0 : 0.0 });
		else if constexpr (std::is_same_v<T, FILTER_ITEM_COLOR>) {
			ResetItem r{ ResetItem::kColor, p };
			r.color = (static_cast<uint32_t>(p->value.r) << 16) | (static_cast<uint32_t>(p->value.g) << 8) | p->value.b;
			r.alpha = p->value.a;
			items.push_back(r);
		} else if constexpr (std::is_same_v<T, FILTER_ITEM_COLOR_LIST<kGradientColors>>) items.push_back(ResetItem{ ResetItem::kColorList, p });
		else if constexpr (std::is_same_v<T, FILTER_ITEM_DATA<BridgeLines>>) items.push_back(ResetItem{ ResetItem::kData, p });
	}

	// X・Y のトラック。FILTER_ITEM_TRACK_GROUP はSDKの例どおりでも起動時に落ちたので、普通のトラックとして並べる（未確認事項3）
	void xy(LPCWSTR x_name, LPCWSTR y_name, double x, double y, FILTER_ITEM_TRACK** out_x, FILTER_ITEM_TRACK** out_y) {
		auto* tx = new FILTER_ITEM_TRACK(x_name, x, -kPosRange, kPosRange, 0.1);
		auto* ty = new FILTER_ITEM_TRACK(y_name, y, -kPosRange, kPosRange, 0.1);
		list_.push_back(tx);
		list_.push_back(ty);
		record(tx);
		record(ty);
		*out_x = tx;
		*out_y = ty;
	}

	void hide(LPCWSTR target, LPCWSTR condition, Op op, int value) { rules_.push_back({ target, condition, op, value }); }

	// 区切り sep と、その後ろ（次の区切りかグループの前まで）の項目をまとめて隠す
	void hide_after(LPCWSTR sep, LPCWSTR condition, Op op, int value) {
		bool inside = false;
		for (void* p : list_) {
			const auto* h = static_cast<const Head*>(p);
			const std::wstring type = h->type;
			if (type == L"separator" || type == L"group") {
				if (inside) break;
				inside = type == L"separator" && h->name == sep;
				if (inside) hide(sep, condition, op, value);
				continue;
			}
			if (!inside || type == L"button" || type == L"hiderule" || type == L"data" || !h->name) continue;
			hide(h->name, condition, op, value);
		}
	}

	void** finish() {
		// グループを隠すルールは、グループの中の項目それぞれに付け直す。
		// 実機では、グループを隠すと見出しだけ消え、中の項目は自分のルールも効かずに出たままになった（未確認事項5）。
		// ボタンは非表示ルールの対象外なので、ボタンだけのグループはグループのルールを残す
		std::vector<Rule> rules;
		for (auto& r : rules_) {
			auto members = group_members(r.target);
			if (!members.found) {
				rules.push_back(r);
				continue;
			}
			for (LPCWSTR m : members.names) rules.push_back({ m, r.condition, r.op, r.value });
			if (members.names.empty()) rules.push_back(r);
		}
		// 非表示ルールは最後にまとめて並べる
		for (auto& r : rules) add<FILTER_ITEM_HIDE_RULE>(r.target, r.condition, r.op, r.value);
		list_.push_back(nullptr);
		return list_.data();
	}

	int count() const { return static_cast<int>(list_.size()) - 1; }

private:
	struct Rule {
		LPCWSTR target;
		LPCWSTR condition;
		Op op;
		int value;
	};
	struct Head {
		LPCWSTR type;
		LPCWSTR name;
	};
	struct Members {
		bool found = false;
		bool has_button = false;
		std::vector<LPCWSTR> names;	 // 値を持つ項目と区切り
	};

	// グループの中（次のグループまで）の項目の名前
	Members group_members(LPCWSTR group) const {
		Members m;
		const std::wstring target = group;
		bool inside = false;
		for (void* p : list_) {
			const auto* h = static_cast<const Head*>(p);
			const std::wstring type = h->type;
			if (type == L"group") {
				if (inside) break;
				inside = (h->name && target == h->name);
				m.found = m.found || inside;
				continue;
			}
			if (!inside) continue;
			if (type == L"button") {
				m.has_button = true;
				continue;
			}
			if (type == L"hiderule" || !h->name) continue;
			m.names.push_back(h->name);
		}
		return m;
	}

	std::deque<std::wstring> names_;
	std::vector<void*> list_;
	std::vector<Rule> rules_;
	std::deque<ResetGroup> resets_;
};

struct State {
	Items items{};
	Builder builder;
	void** list = nullptr;
};

State* build() {
	auto* st = new State();
	auto& b = st->builder;
	auto& it = st->items;

	//------------------------------------------------------------------
	// プリセット
	b.add<FILTER_ITEM_GROUP>(L"プリセット", false);
	const int n_presets = std::min(presets::count(), 63);
	for (int i = 0; i < n_presets; i++) g_preset_list[i] = FILTER_ITEM_SELECT::ITEM{ presets::get(i).name, i };
	g_preset_list[n_presets] = FILTER_ITEM_SELECT::ITEM{ nullptr, 0 };
	it.preset = b.add<FILTER_ITEM_SELECT>(L"プリセット::種類", 0, g_preset_list);
	b.add<FILTER_ITEM_BUTTON>(L"適用", &buttons::on_apply_preset);

	//------------------------------------------------------------------
	// 全体
	b.add<FILTER_ITEM_GROUP>(L"全体", false);
	it.edge_blur = b.track(L"全体::縁のぼかし", 0.0, 0.0, 100.0, 0.1);
	it.exposure = b.track(L"全体::露出", 1.0, 0.1, 10.0, 0.01);
	it.composite = b.add<FILTER_ITEM_SELECT>(L"全体::元画像に重ねる", kCompositeNone, g_composite_list);
	it.layer_place = b.add<FILTER_ITEM_SELECT>(L"全体::別レイヤーの位置", kPlaceCenter, g_place_list);	// 始点・速度マップ・ブリッジ・塗り・絵の切りかえ（S15）
	it.output = b.add<FILTER_ITEM_SELECT>(L"全体::出力", kOutputResult, g_output_list);
	it.char_delay = b.track(L"全体::オブジェクト毎の遅延", 0.0, 0.0, 10.0, 0.01);
	it.char_order = b.add<FILTER_ITEM_SELECT>(L"全体::順番", kOrderForward, g_char_order_list);
	it.char_seed = b.track(L"順番::シード", 0.0, 0.0, kSeedMax, 1.0);
	b.hide(L"順番::シード", L"全体::順番", Op::NOT_EQUAL, kOrderRandom);

	b.reset_button();

	//------------------------------------------------------------------
	// 基本（開いておく）
	b.add<FILTER_ITEM_GROUP>(L"基本", true);
	it.drive = b.add<FILTER_ITEM_SELECT>(L"進め方", kDriveSpeed, g_drive_list);
	it.speed = b.track(L"速度", 500.0, 0.0, 10000.0, 0.1);
	it.progress = b.track(L"進行度", 0.0, 0.0, 100.0, 0.01);
	// 進め方「時間」（S12）：画像の大きさに関係なく、この秒数でちょうど埋まる
	it.ease_duration = b.track(L"かかる時間", 2.0, 0.01, 600.0, 0.01);
	it.ease_mode = b.add<FILTER_ITEM_SELECT>(L"イージング", kEaseLinear, g_ease_list);
	it.ease_power = b.track(L"イージング::強さ", 3.0, 1.0, 10.0, 0.01);
	it.source = b.add<FILTER_ITEM_SELECT>(L"始点", kSourcePoints, g_source_list);
	it.point_count = b.add<FILTER_ITEM_SELECT>(L"点の数", 1, g_count_list);
	b.add<FILTER_ITEM_SEPARATOR>(L"点1");
	b.xy(L"点1::X", L"点1::Y", 0.0, 0.0, &it.point[0].x, &it.point[0].y);
	it.point[0].radius = b.track(L"点1::半径", 4.0, 0.0, 1000.0, 0.1);
	it.point[0].delay = b.track(L"点1::遅延", 0.0, 0.0, 100.0, 0.01);
	b.hide(L"進行度", L"進め方", Op::NOT_EQUAL, kDriveProgress);
	b.hide(L"速度", L"進め方", Op::NOT_EQUAL, kDriveSpeed);	// 進行度のときは速度を隠す（実機の要望）
	for (LPCWSTR target : { L"かかる時間", L"イージング", L"イージング::強さ" }) b.hide(target, L"進め方", Op::NOT_EQUAL, kDriveTime);
	b.hide(L"イージング::強さ", L"イージング", Op::EQUAL, kEaseLinear);
	b.hide(L"点の数", L"始点", Op::NOT_EQUAL, kSourcePoints);
	b.hide(L"点1::X", L"始点", Op::NOT_EQUAL, kSourcePoints);
	b.hide(L"点1::Y", L"始点", Op::NOT_EQUAL, kSourcePoints);
	b.hide(L"点1::半径", L"始点", Op::NOT_EQUAL, kSourcePoints);
	b.hide(L"点1::遅延", L"始点", Op::NOT_EQUAL, kSourcePoints);
	b.hide(L"点1", L"始点", Op::NOT_EQUAL, kSourcePoints);
	b.hide(L"点1", L"点の数", Op::LESS, 2);
	// 点2〜5：点の数を増やすと、区切り「点k」とその項目が出る
	const double default_xy[kMaxPoints][2] = { { 0, 0 }, { -100, 0 }, { 100, 0 }, { 0, -100 }, { 0, 100 } };
	for (int k = 2; k <= kMaxPoints; k++) {
		auto& p = it.point[k - 1];
		std::wstring prefix = L"点" + std::to_wstring(k);
		LPCWSTR sep = b.name(prefix);
		b.add<FILTER_ITEM_SEPARATOR>(sep);
		LPCWSTR px = b.name(prefix + L"::X");
		LPCWSTR py = b.name(prefix + L"::Y");
		b.xy(px, py, default_xy[k - 1][0], default_xy[k - 1][1], &p.x, &p.y);
		LPCWSTR radius = b.name(prefix + L"::半径");
		LPCWSTR delay = b.name(prefix + L"::遅延");
		p.radius = b.track(radius, 4.0, 0.0, 1000.0, 0.1);
		p.delay = b.track(delay, 0.0, 0.0, 100.0, 0.01);
		for (LPCWSTR target : { sep, px, py, radius, delay }) {
			b.hide(target, L"点の数", Op::LESS, k);
			b.hide(target, L"始点", Op::NOT_EQUAL, kSourcePoints);
		}
	}
	b.add<FILTER_ITEM_SEPARATOR>(L"共通");
	it.border_strength = b.track(L"境界の強さ", 100.0, 0.0, 100.0, 0.1);
	it.trail = b.add<FILTER_ITEM_CHECK>(L"動きの跡を残す", true);	// 点と乱流ノイズに移動を付けたとき（S15）
	it.reverse = b.add<FILTER_ITEM_CHECK>(L"逆再生", false);
	it.loop = b.add<FILTER_ITEM_SELECT>(L"ループ", kLoopNone, g_loop_list);
	it.loop_period = b.track(L"ループ::周期", 2.0, 0.1, 600.0, 0.01);
	b.hide(L"ループ::周期", L"ループ", Op::EQUAL, kLoopNone);
	it.view = b.add<FILTER_ITEM_SELECT>(L"表示", kViewResult, g_view_list);
	b.reset_button();

	//------------------------------------------------------------------
	// 退場（S16）：クリップの終わりに合わせて消える
	b.add<FILTER_ITEM_GROUP>(L"退場", false);
	it.exit_kind = b.add<FILTER_ITEM_SELECT>(L"退場::種類", kExitNone, g_exit_list);
	it.exit_length = b.track(L"退場::長さ", 1.0, 0.01, 600.0, 0.01);
	it.exit_ease = b.add<FILTER_ITEM_SELECT>(L"退場::イージング", kEaseLinear, g_ease_list);
	it.exit_power = b.track(L"退場::強さ", 3.0, 1.0, 10.0, 0.01);
	for (LPCWSTR target : { L"退場::長さ", L"退場::イージング", L"退場::強さ" }) b.hide(target, L"退場::種類", Op::EQUAL, kExitNone);
	b.hide(L"退場::強さ", L"退場::イージング", Op::EQUAL, kEaseLinear);

	b.reset_button();

	//------------------------------------------------------------------
	// ノイズ始点
	b.add<FILTER_ITEM_GROUP>(L"ノイズ始点", false);
	b.hide(L"ノイズ始点", L"始点", Op::NOT_EQUAL, kSourceNoise);
	it.noise_duration = b.track(L"ノイズ始点::持続時間", 2.0, 0.0, 100.0, 0.01);
	it.noise_complexity = b.track(L"ノイズ始点::複雑さ", 4.0, 1.0, 10.0, 1.0);
	it.noise_evolution = b.track(L"ノイズ始点::変化", 0.0, -kAngleRange, kAngleRange, 0.1);
	it.noise_scale = b.track(L"ノイズ始点::大きさ", 200.0, 1.0, 5000.0, 0.1);
	b.xy(L"ノイズ始点::X", L"ノイズ始点::Y", 0.0, 0.0, &it.noise_x, &it.noise_y);
	it.noise_contrast = b.track(L"ノイズ始点::コントラスト", 100.0, 0.0, 1000.0, 0.1);
	it.noise_seed = b.track(L"ノイズ始点::シード", 0.0, 0.0, kSeedMax, 1.0);

	b.reset_button();

	//------------------------------------------------------------------
	// レイヤー始点
	b.add<FILTER_ITEM_GROUP>(L"レイヤー始点", false);
	b.hide(L"レイヤー始点", L"始点", Op::NOT_EQUAL, kSourceLayer);
	it.source_layer = b.track(L"レイヤー始点::レイヤー", 0.0, 0.0, 1000.0, 1.0, L"なし");
	it.source_channel = b.add<FILTER_ITEM_SELECT>(L"レイヤー始点::チャンネル", kChannelAlpha, g_source_channel_list);

	b.reset_button();

	//------------------------------------------------------------------
	// 辺始点（S9）
	b.add<FILTER_ITEM_GROUP>(L"辺始点", false);
	b.hide(L"辺始点", L"始点", Op::NOT_EQUAL, kSourceEdge);
	it.edge_kind = b.add<FILTER_ITEM_SELECT>(L"辺始点::種類", kEdgeDirection, g_edge_kind_list);
	it.edge_angle = b.track(L"辺始点::向き", 0.0, -kAngleRange, kAngleRange, 0.1);
	b.hide(L"辺始点::向き", L"辺始点::種類", Op::NOT_EQUAL, kEdgeDirection);

	b.reset_button();

	//------------------------------------------------------------------
	// 明るさ始点（S9）
	b.add<FILTER_ITEM_GROUP>(L"明るさ始点", false);
	b.hide(L"明るさ始点", L"始点", Op::NOT_EQUAL, kSourceBrightness);
	it.value_channel = b.add<FILTER_ITEM_SELECT>(L"明るさ始点::種類", kChannelLuma, g_value_channel_list);
	it.value_duration = b.track(L"明るさ始点::持続時間", 2.0, 0.0, 100.0, 0.01);
	it.value_contrast = b.track(L"明るさ始点::コントラスト", 100.0, 0.0, 1000.0, 0.1);
	it.value_invert = b.add<FILTER_ITEM_CHECK>(L"明るさ始点::暗い所から", false);

	b.reset_button();

	//------------------------------------------------------------------
	// 分割ディレイ（S12）：1枚の画像の中の離れた形（かたまり）を、順番に始める。
	// 項目の内部の名前は「かたまり::」のまま（保存したプロジェクトの値を残すため）
	b.add<FILTER_ITEM_GROUP>(L"分割ディレイ", false);
	it.parts_on = b.add<FILTER_ITEM_CHECK>(L"かたまり::オン", false);
	it.part_split = b.add<FILTER_ITEM_SELECT>(L"かたまり::分け方", kSplitApart, g_part_split_list);	 // S16
	it.part_color = b.track(L"かたまり::色の差", 15.0, 1.0, 100.0, 0.1);
	it.part_min = b.track(L"かたまり::小さい色をまとめる", 12.0, 0.0, 1000.0, 0.1, L"なし");
	it.part_delay = b.track(L"かたまり::遅延", 0.1, 0.0, 10.0, 0.01);
	it.part_order = b.add<FILTER_ITEM_SELECT>(L"かたまり::順番", kPartLeft, g_part_order_list);
	it.part_seed = b.track(L"かたまり::シード", 0.0, 0.0, kSeedMax, 1.0);
	it.part_gap = b.track(L"かたまり::まとめる距離", 0.0, 0.0, 1000.0, 0.1, L"なし");
	for (LPCWSTR target : { L"かたまり::分け方", L"かたまり::色の差", L"かたまり::小さい色をまとめる", L"かたまり::遅延", L"かたまり::順番", L"かたまり::シード", L"かたまり::まとめる距離" })
		b.hide(target, L"かたまり::オン", Op::EQUAL, 0);
	b.hide(L"かたまり::色の差", L"かたまり::分け方", Op::EQUAL, kSplitApart);
	b.hide(L"かたまり::小さい色をまとめる", L"かたまり::分け方", Op::EQUAL, kSplitApart);
	b.hide(L"かたまり::まとめる距離", L"かたまり::分け方", Op::NOT_EQUAL, kSplitApart);
	b.hide(L"かたまり::シード", L"かたまり::順番", Op::NOT_EQUAL, kPartRandom);

	b.reset_button();

	//------------------------------------------------------------------
	// 輪郭を先に（S10）：縁に沿って線が先に走り、そのあと中が埋まる
	b.add<FILTER_ITEM_GROUP>(L"輪郭を先に", false);
	it.outline_first = b.add<FILTER_ITEM_CHECK>(L"輪郭::オン", false);
	it.outline_width = b.track(L"輪郭::太さ", 6.0, 1.0, 200.0, 0.1);
	it.outline_inner = b.track(L"輪郭::中の開始", 100.0, 0.0, 100.0, 0.1);
	b.hide(L"輪郭::太さ", L"輪郭::オン", Op::EQUAL, 0);
	b.hide(L"輪郭::中の開始", L"輪郭::オン", Op::EQUAL, 0);

	b.reset_button();

	//------------------------------------------------------------------
	// 手描き（S15）：クレヨンで塗るように、1本の線が行ったり来たりしながら埋める
	b.add<FILTER_ITEM_GROUP>(L"手描き", false);
	it.stroke_on = b.add<FILTER_ITEM_CHECK>(L"手描き::オン", false);
	it.stroke_width = b.track(L"手描き::線の太さ", 14.0, 1.0, 500.0, 0.1);
	it.stroke_gap = b.track(L"手描き::間隔", 110.0, 10.0, 500.0, 0.1);
	it.stroke_angle = b.track(L"手描き::向き", -55.0, -kAngleRange, kAngleRange, 0.1);
	it.stroke_rough = b.track(L"手描き::乱れ", 40.0, 0.0, 100.0, 0.1);
	it.stroke_grain = b.track(L"手描き::かすれ", 50.0, 0.0, 100.0, 0.1, L"なし");
	it.stroke_settle = b.add<FILTER_ITEM_CHECK>(L"手描き::すき間を後で埋める", true);
	it.stroke_seed = b.track(L"手描き::シード", 0.0, 0.0, kSeedMax, 1.0);
	for (LPCWSTR target : { L"手描き::線の太さ", L"手描き::間隔", L"手描き::向き", L"手描き::乱れ", L"手描き::かすれ", L"手描き::すき間を後で埋める", L"手描き::シード" })
		b.hide(target, L"手描き::オン", Op::EQUAL, 0);

	b.reset_button();

	//------------------------------------------------------------------
	// 速度マップ
	b.add<FILTER_ITEM_GROUP>(L"速度マップ", false);
	it.map_influence = b.track(L"速度マップ::影響度", 100.0, -400.0, 400.0, 0.1);
	it.map_border = b.add<FILTER_ITEM_CHECK>(L"境界で減速", false);
	it.map_border_blur = b.track(L"境界で減速::ぼかし", 10.0, 0.0, 500.0, 0.1);
	it.map_border_erode = b.track(L"境界で減速::侵食", 2.0, 0.0, 500.0, 0.1);
	it.map_flow = b.add<FILTER_ITEM_CHECK>(L"形に沿う流れ", false);	// 初期はオフ（先端が円く広がる。実機の要望）
	it.map_turbulence = b.add<FILTER_ITEM_CHECK>(L"乱流ノイズ", false);
	it.map_layer = b.track(L"速度マップ::レイヤー", 0.0, 0.0, 1000.0, 1.0, L"なし");
	it.map_channel = b.add<FILTER_ITEM_SELECT>(L"速度マップ::チャンネル", kChannelLuma, g_map_channel_list);
	it.map_image = b.add<FILTER_ITEM_CHECK>(L"元画像の色", false);
	it.map_image_channel = b.add<FILTER_ITEM_SELECT>(L"元画像の色::種類", kChannelLuma, g_map_image_channel_list);
	b.hide(L"元画像の色::種類", L"元画像の色", Op::EQUAL, 0);
	b.hide(L"境界で減速::ぼかし", L"境界で減速", Op::EQUAL, 0);
	b.hide(L"境界で減速::侵食", L"境界で減速", Op::EQUAL, 0);

	b.reset_button();

	//------------------------------------------------------------------
	// 形に沿う流れ
	b.add<FILTER_ITEM_GROUP>(L"流れ::形に沿う流れ", false);
	b.hide(L"流れ::形に沿う流れ", L"形に沿う流れ", Op::EQUAL, 0);
	it.flow_outline = b.add<FILTER_ITEM_SELECT>(L"流れ::輪郭", kOutlineAlpha, g_outline_list);
	it.flow_threshold = b.track(L"流れ::しきい値", 50.0, 0.0, 100.0, 0.1);
	it.flow_smoothness = b.track(L"流れ::なめらかさ", 2.0, 0.0, 50.0, 0.1);
	it.flow_lines = b.track(L"流れ::筋の数", 4.0, 1.0, 50.0, 1.0);
	it.flow_line_width = b.track(L"流れ::筋の幅", 40.0, 0.0, 100.0, 0.1);
	it.flow_inset = b.track(L"流れ::縁からの距離", 1.0, 0.0, 100.0, 0.1);
	it.flow_softness = b.track(L"流れ::やわらかさ", 50.0, 0.0, 100.0, 0.1);
	it.flow_invert = b.add<FILTER_ITEM_CHECK>(L"流れ::反転", false);
	b.hide(L"流れ::なめらかさ", L"流れ::輪郭", Op::EQUAL, kOutlineAlpha);

	b.reset_button();

	//------------------------------------------------------------------
	// 乱流ノイズ
	b.add<FILTER_ITEM_GROUP>(L"乱流::乱流ノイズ", false);
	b.hide(L"乱流::乱流ノイズ", L"乱流ノイズ", Op::EQUAL, 0);
	it.turb_complexity = b.track(L"乱流::複雑さ", 3.0, 1.0, 10.0, 1.0);
	it.turb_evolution = b.track(L"乱流::変化", 0.0, -kAngleRange, kAngleRange, 0.1);
	it.turb_scale = b.track(L"乱流::大きさ", 100.0, 1.0, 5000.0, 0.1);
	it.turb_brightness = b.track(L"乱流::明るさ", 0.0, -100.0, 100.0, 0.1);
	it.turb_contrast = b.track(L"乱流::コントラスト", 100.0, 0.0, 1000.0, 0.1);
	it.turb_seed = b.track(L"乱流::シード", 0.0, 0.0, kSeedMax, 1.0);

	b.reset_button();

	//------------------------------------------------------------------
	// 境界とブリッジ
	b.add<FILTER_ITEM_GROUP>(L"境界とブリッジ", false);
	it.border_expand = b.track(L"境界の拡張", 0.0, -100.0, 100.0, 0.1);
	it.wall_mode = b.add<FILTER_ITEM_SELECT>(L"線画::線を境界に", kWallNone, g_wall_list);
	it.wall_threshold = b.track(L"線画::しきい値", 50.0, 0.0, 100.0, 0.1);
	b.hide(L"線画::しきい値", L"線画::線を境界に", Op::EQUAL, kWallNone);
	it.bridge_auto = b.add<FILTER_ITEM_CHECK>(L"ブリッジ::自動", true);
	it.bridge_max_distance = b.track(L"ブリッジ::最大距離", 0.0, 0.0, 5000.0, 1.0, L"無制限");
	it.bridge_lines = b.add<FILTER_ITEM_CHECK>(L"ブリッジ::線", false);
	// ボタンは非表示ルールの対象外。グループに入れて隠しても見出ししか消えなかった（実機、docs/05 #5）ので、常に出しておく
	b.add<FILTER_ITEM_BUTTON>(L"線を追加", &buttons::on_add_bridge_line);
	b.add<FILTER_ITEM_BUTTON>(L"線を削除", &buttons::on_remove_bridge_line);
	it.bridge_layer = b.track(L"ブリッジ::レイヤー", 0.0, 0.0, 1000.0, 1.0, L"なし");
	it.bridge_channel = b.add<FILTER_ITEM_SELECT>(L"ブリッジ::チャンネル", kChannelAlpha, g_bridge_channel_list);
	it.bridge_thickness = b.track(L"ブリッジ::太さ", 3.0, 1.0, 200.0, 0.1);
	it.bridge_data = b.add<FILTER_ITEM_DATA<BridgeLines>>(L"ブリッジ::線データ");
	b.hide(L"ブリッジ::最大距離", L"ブリッジ::自動", Op::EQUAL, 0);

	b.reset_button();

	//------------------------------------------------------------------
	// 塗り1〜5
	// 1つのグループ「塗り」に、塗りの数と、区切り「塗りk」ごとの項目を並べる。塗りの数を増やすと区切りと項目が出る
	b.add<FILTER_ITEM_GROUP>(L"塗り", false);
	it.fill_count = b.add<FILTER_ITEM_SELECT>(L"塗りの数", 1, g_count_list);
	for (int k = 1; k <= kMaxFills; k++) {
		auto& f = it.fill[k - 1];
		std::wstring g = L"塗り" + std::to_wstring(k);
		auto n = [&](const wchar_t* s) { return b.name(g + L"::" + s); };
		LPCWSTR sep = b.name(g);
		b.add<FILTER_ITEM_SEPARATOR>(sep);

		f.on = b.add<FILTER_ITEM_CHECK>(n(L"オン"), true);	// S15
		LPCWSTR mode = n(L"塗り方");
		f.mode = b.add<FILTER_ITEM_SELECT>(mode, k == 1 ? kFillOriginal : kFillColor, g_fill_mode_list);
		LPCWSTR color = n(L"色");
		f.color = b.add<FILTER_ITEM_COLOR>(color, FILTER_ITEM_COLOR::FLAG_USE_ALPHA_CHANNEL, PIXEL_RGBA(255, 255, 255, 255));
		LPCWSTR gradient = n(L"グラデーション");
		f.gradient = b.add<FILTER_ITEM_COLOR_LIST<kGradientColors>>(
			gradient, FILTER_ITEM_COLOR_LIST_FLAG::USE_POSITION | FILTER_ITEM_COLOR_LIST_FLAG::USE_ALPHA_CHANNEL,
			PIXEL_RGBA(255, 255, 255, 255), PIXEL_RGBA(64, 192, 255, 255));
		f.gradient->value[0].position = 0;
		f.gradient->value[1].position = 10000;
		LPCWSTR space = n(L"色空間");
		f.space = b.add<FILTER_ITEM_SELECT>(space, kSpaceRgb, g_space_list);  // S17
		LPCWSTR mapping = n(L"割り当て");
		f.mapping = b.add<FILTER_ITEM_SELECT>(mapping, kMapTrail, g_mapping_list);
		LPCWSTR layer = n(L"レイヤー");
		f.layer = b.track(layer, 0.0, 0.0, 1000.0, 1.0, L"なし");
		LPCWSTR tile = n(L"並べる");
		f.tile = b.add<FILTER_ITEM_CHECK>(tile, false);
		f.duration = b.track(n(L"持続時間"), 1.0, 0.01, 100.0, 0.01);
		f.start = b.track(n(L"開始"), 15.0 * (k - 1), 0.0, 1000.0, 0.1);	// 塗り1は0、2は15、3は30…（実機の要望）
		f.end = b.track(n(L"終了"), 0.0, 0.0, 1000.0, 0.1, L"なし");
		f.repeat = b.track(n(L"繰り返し"), 1.0, 1.0, 50.0, 1.0);
		f.grow = b.track(n(L"拡大縮小"), 0.0, -200.0, 200.0, 0.1);
		f.blur = b.track(n(L"ぼかし"), 0.0, 0.0, 500.0, 0.1);
		f.displace = b.track(n(L"ディスプレイス"), 0.0, 0.0, 500.0, 0.1);
		f.displace_size = b.track(n(L"大きさ"), 50.0, 1.0, 2000.0, 0.1);
		f.seed = b.track(n(L"シード"), 0.0, 0.0, kSeedMax, 1.0);
		f.keep_shape = b.add<FILTER_ITEM_CHECK>(n(L"形を保つ"), true);  // 初めからオン（実機の要望）
		f.order = b.add<FILTER_ITEM_SELECT>(n(L"順序"), k, g_count_list);
		f.blend = b.add<FILTER_ITEM_SELECT>(n(L"合成"), kBlendNormal, g_blend_list);
		f.opacity = b.track(n(L"不透明度"), 100.0, 0.0, 100.0, 0.1);

		b.hide(color, mode, Op::NOT_EQUAL, kFillColor);
		b.hide(gradient, mode, Op::NOT_EQUAL, kFillGradient);
		b.hide(space, mode, Op::NOT_EQUAL, kFillGradient);
		b.hide(mapping, mode, Op::NOT_EQUAL, kFillGradient);
		b.hide(layer, mode, Op::NOT_EQUAL, kFillLayer);
		b.hide(tile, mode, Op::NOT_EQUAL, kFillLayer);
		if (k >= 2) b.hide_after(sep, L"塗りの数", Op::LESS, k);
	}
	// 重ねる順の入れ替え（S15）。ボタンは隠せないので、いつも出ている
	b.add<FILTER_ITEM_SEPARATOR>(L"重ねる順");
	it.move_fill = b.add<FILTER_ITEM_SELECT>(L"重ねる順::動かす塗り", 1, g_move_fill_list);
	b.add<FILTER_ITEM_BUTTON>(L"1つ上に重ねる", &buttons::on_fill_up);
	b.add<FILTER_ITEM_BUTTON>(L"1つ下に重ねる", &buttons::on_fill_down);

	b.reset_button();

	//------------------------------------------------------------------
	// 絵の切りかえ（S15）：塗られた所から、別のレイヤーの絵に変わる
	b.add<FILTER_ITEM_GROUP>(L"絵の切りかえ", false);
	it.switch_layer = b.track(L"切りかえ::次の絵のレイヤー", 0.0, 0.0, 1000.0, 1.0, L"なし");
	it.switch_base = b.add<FILTER_ITEM_SELECT>(L"切りかえ::元の絵", kSwitchErase, g_switch_base_list);

	b.reset_button();

	//------------------------------------------------------------------
	// 先端の光（S13）：先端の芯を光らせ、周りに光をにじませる
	b.add<FILTER_ITEM_GROUP>(L"先端の光", false);
	it.light_amount = b.track(L"光::強さ", 0.0, 0.0, 500.0, 0.1, L"なし");
	it.light_front = b.add<FILTER_ITEM_SELECT>(L"光::光る先端", kFrontNow, g_front_list);
	it.light_core = b.add<FILTER_ITEM_COLOR>(L"光::芯の色", 0, PIXEL_RGBA(255, 255, 255, 255));
	it.light_tint = b.add<FILTER_ITEM_SELECT>(L"光::光の色の種類", kTintColor, g_tint_list);
	it.light_color = b.add<FILTER_ITEM_COLOR>(L"光::光の色", 0, PIXEL_RGBA(64, 160, 255, 255));
	it.light_width = b.track(L"光::太さ", 3.0, 0.5, 200.0, 0.1);
	it.light_tail = b.track(L"光::尾の長さ", 40.0, 1.0, 2000.0, 0.1);
	it.light_spread = b.track(L"光::広がり", 40.0, 2.0, 500.0, 0.1);
	it.light_spill = b.track(L"光::はみ出し", 100.0, 0.0, 100.0, 0.1);
	it.light_spark = b.track(L"光::きらめき", 30.0, 0.0, 100.0, 0.1, L"なし");
	it.light_spark_size = b.track(L"光::きらめきの大きさ", 12.0, 2.0, 500.0, 0.1);
	it.light_spark_speed = b.track(L"光::きらめきの速さ", 1.0, 0.0, 100.0, 0.01);
	it.light_streak = b.track(L"光::筋の強さ", 0.0, 0.0, 200.0, 0.1, L"なし");
	it.light_streak_length = b.track(L"光::筋の長さ", 80.0, 4.0, 1000.0, 0.1);
	it.light_streak_angle = b.track(L"光::筋の向き", 0.0, -kAngleRange, kAngleRange, 0.1);
	it.light_streak_lines = b.add<FILTER_ITEM_SELECT>(L"光::筋の数", 1, g_streak_list);
	it.light_seed = b.track(L"光::シード", 0.0, 0.0, kSeedMax, 1.0);
	b.hide(L"光::光の色", L"光::光の色の種類", Op::NOT_EQUAL, kTintColor);

	b.reset_button();

	//------------------------------------------------------------------
	// 先端の粒（S15）：塗りが進んだ所から、しずく・火花・紙ふぶきが飛ぶ
	b.add<FILTER_ITEM_GROUP>(L"先端の粒", false);
	it.grain_amount = b.track(L"粒::量", 0.0, 0.0, 500.0, 0.1, L"なし");
	it.grain_kind = b.add<FILTER_ITEM_SELECT>(L"粒::種類", kGrainDrop, g_grain_kind_list);
	it.grain_size = b.track(L"粒::大きさ", 6.0, 0.5, 200.0, 0.1);
	it.grain_distance = b.track(L"粒::飛ぶ距離", 60.0, 0.0, 2000.0, 0.1);
	it.grain_fall = b.track(L"粒::落ちる距離", 60.0, -2000.0, 2000.0, 0.1);
	it.grain_life = b.track(L"粒::寿命", 0.8, 0.05, 30.0, 0.01);
	it.grain_spread = b.track(L"粒::広がり", 90.0, 0.0, 360.0, 0.1);
	it.grain_tint = b.add<FILTER_ITEM_SELECT>(L"粒::色の種類", kGrainFill, g_grain_tint_list);
	it.grain_color = b.add<FILTER_ITEM_COLOR>(L"粒::色", 0, PIXEL_RGBA(255, 176, 48, 255));
	it.grain_seed = b.track(L"粒::シード", 0.0, 0.0, kSeedMax, 1.0);
	b.hide(L"粒::色", L"粒::色の種類", Op::NOT_EQUAL, kGrainColor);

	b.reset_button();

	//------------------------------------------------------------------
	// かけら（S15）：小さく割れたかけらごとに、開きながら・飛んできながら出る
	b.add<FILTER_ITEM_GROUP>(L"かけら", false);
	it.shard_size = b.track(L"かけら::大きさ", 0.0, 0.0, 1000.0, 0.1, L"なし");
	it.shard_shape = b.add<FILTER_ITEM_SELECT>(L"かけら::形", kShardCrack, g_shard_shape_list);
	it.shard_motion = b.add<FILTER_ITEM_SELECT>(L"かけら::動き", kShardOpen, g_shard_motion_list);
	it.shard_width = b.track(L"かけら::幅", 120.0, 1.0, 5000.0, 0.1);
	it.shard_distance = b.track(L"かけら::飛ぶ距離", 80.0, 0.0, 2000.0, 0.1);
	it.shard_spin = b.track(L"かけら::回転", 90.0, 0.0, 3600.0, 0.1);
	it.shard_vary = b.track(L"かけら::ばらつき", 50.0, 0.0, 100.0, 0.1);
	it.shard_seed = b.track(L"かけら::シード", 0.0, 0.0, kSeedMax, 1.0);
	b.hide(L"かけら::飛ぶ距離", L"かけら::動き", Op::NOT_EQUAL, kShardFly);

	b.reset_button();

	//------------------------------------------------------------------
	// 先端のゆらぎ（S9）
	b.add<FILTER_ITEM_GROUP>(L"先端のゆらぎ", false);
	it.wobble_amount = b.track(L"ゆらぎ::強さ", 0.0, 0.0, 200.0, 0.1);
	it.wobble_size = b.track(L"ゆらぎ::大きさ", 30.0, 1.0, 2000.0, 0.1);
	it.wobble_speed = b.track(L"ゆらぎ::速さ", 1.0, 0.0, 100.0, 0.01);
	it.wobble_seed = b.track(L"ゆらぎ::シード", 0.0, 0.0, kSeedMax, 1.0);

	b.reset_button();

	//------------------------------------------------------------------
	// 先端の網点（S10）：先端から「幅」の間を、網点・ディザ・線の模様でだんだん埋める
	b.add<FILTER_ITEM_GROUP>(L"先端の網点", false);
	it.tip_width = b.track(L"網点::幅", 0.0, 0.0, 1000.0, 0.1, L"なし");
	it.tip_size = b.track(L"網点::大きさ", 10.0, 2.0, 200.0, 0.1);
	it.tip_angle = b.track(L"網点::角度", 45.0, -kAngleRange, kAngleRange, 0.1);
	it.tip_pattern = b.add<FILTER_ITEM_SELECT>(L"網点::種類", kTipDots, g_tip_pattern_list);

	b.reset_button();

	//------------------------------------------------------------------
	// 先端の縁取り（S10）：今の先端に、幅 px の色の線を付ける（速さで太さが変わらない）
	b.add<FILTER_ITEM_GROUP>(L"先端の縁取り", false);
	it.line_width = b.track(L"縁取り::幅", 0.0, 0.0, 200.0, 0.1, L"なし");
	it.line_color = b.add<FILTER_ITEM_COLOR>(L"縁取り::色", FILTER_ITEM_COLOR::FLAG_USE_ALPHA_CHANNEL, PIXEL_RGBA(255, 255, 255, 255));
	it.line_glow = b.track(L"縁取り::光", 0.0, 0.0, 200.0, 0.1);
	it.line_opacity = b.track(L"縁取り::不透明度", 100.0, 0.0, 100.0, 0.1);

	b.reset_button();

	//------------------------------------------------------------------
	// 先端のゆがみ（S12）：塗られた直後の絵を波打たせ、先端から「幅」px で落ち着かせる
	b.add<FILTER_ITEM_GROUP>(L"先端のゆがみ", false);
	it.warp_amount = b.track(L"ゆがみ::強さ", 0.0, 0.0, 200.0, 0.1, L"なし");
	it.warp_width = b.track(L"ゆがみ::幅", 120.0, 1.0, 2000.0, 0.1);
	it.warp_size = b.track(L"ゆがみ::大きさ", 30.0, 1.0, 2000.0, 0.1);
	it.warp_speed = b.track(L"ゆがみ::速さ", 1.0, 0.0, 100.0, 0.01);
	it.warp_seed = b.track(L"ゆがみ::シード", 0.0, 0.0, kSeedMax, 1.0);

	b.reset_button();

	//------------------------------------------------------------------
	// 水彩（S12）：先端と縁に色がたまり、中は薄くなる
	b.add<FILTER_ITEM_GROUP>(L"水彩のにじみ", false);
	it.water_amount = b.track(L"水彩::強さ", 0.0, 0.0, 100.0, 0.1, L"なし");
	it.water_bleed = b.track(L"水彩::にじみ", 8.0, 0.0, 200.0, 0.1);
	it.water_pool = b.track(L"水彩::たまりの幅", 8.0, 0.5, 200.0, 0.1);
	it.water_mottle = b.track(L"水彩::むら", 50.0, 0.0, 100.0, 0.1);
	it.water_size = b.track(L"水彩::大きさ", 40.0, 1.0, 2000.0, 0.1);
	it.water_seed = b.track(L"水彩::シード", 0.0, 0.0, kSeedMax, 1.0);

	b.reset_button();

	//------------------------------------------------------------------
	// 液体（S12・S13）：先端と縁を丸く盛り上げ、光を当てる。透かして、後ろの絵を曲げる。項目の内部の名前は「つや::」のまま
	b.add<FILTER_ITEM_GROUP>(L"液体", false);
	it.gloss_amount = b.track(L"つや::強さ", 0.0, 0.0, 100.0, 0.1, L"なし");
	it.gloss_round = b.track(L"つや::丸み", 13.0, 1.0, 200.0, 0.1);
	it.gloss_angle = b.track(L"つや::光の向き", -127.0, -kAngleRange, kAngleRange, 0.1);
	it.gloss_shine = b.track(L"つや::光沢", 95.0, 0.0, 200.0, 0.1);
	it.gloss_clear = b.track(L"つや::透明度", 0.0, 0.0, 100.0, 0.1);
	it.gloss_refract = b.track(L"つや::屈折", 0.0, -500.0, 500.0, 0.1, L"なし");
	it.gloss_back = b.add<FILTER_ITEM_SELECT>(L"つや::透ける物", kBackScreen, g_back_list);

	b.reset_button();

	//------------------------------------------------------------------
	// 品質
	b.add<FILTER_ITEM_GROUP>(L"品質", false);
	it.resolution = b.add<FILTER_ITEM_SELECT>(L"品質::計算解像度", kResFull, g_resolution_list);
	it.antialias = b.add<FILTER_ITEM_CHECK>(L"品質::アンチエイリアス", true);
	it.preview_input = b.add<FILTER_ITEM_CHECK>(L"品質::元画像を薄く", false);

	b.reset_button();

	st->list = b.finish();
	return st;
}

State& state() {
	static State* st = build();
	return *st;
}

} // namespace

const Items& items() { return state().items; }

const ResetGroup* reset_group(int index) {
	const auto& r = state().builder.resets();
	if (index < 0 || index >= static_cast<int>(r.size())) return nullptr;
	return &r[static_cast<size_t>(index)];
}

void** item_list() { return state().list; }

int item_count() { return state().builder.count(); }

} // namespace af2::ui
