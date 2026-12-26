// 1フレームの塗り（docs/01_構成案.md 2章）
//   1. 速度の積み上げ表（中間点つきの速度を台形で足す）
//   2. 入力のアルファから F を作り、T を計算する（キャッシュがあれば使う）
//   3. 今の t（速度モード：表から、進行度モード：見えている所の T の最大 × 進行度。進行度が動くときと「時間」は時間表から）
//      かたまりごとの遅延（S12）では、かたまりごとに別の t になる
//   4. GPU：T を16bit×2に分けて送り、塗る → 重ねる → 水彩・つや → 縁取り → ゆがみ → 仕上げ
#include "engine.h"

#include <algorithm>
#include <functional>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <exception>
#include <string>
#include <vector>

#include "core/arrival.h"
#include "core/char_order.h"
#include "core/color_channel.h"
#include "core/exit_time.h"
#include "core/fill.h"
#include "core/fill_plan.h"
#include "core/half.h"
#include "core/hash.h"
#include "core/image.h"
#include "core/parallel.h"
#include "core/parts.h"
#include "core/pipeline.h"
#include "core/speed_table.h"
#include "clock.h"
#include "effect_data.h"
#include "gpu_cache.h"
#include "items.h"
#include "layers.h"
#include "log.h"
#include "readback.h"
#include "settings.h"
#include "shaders/blur_ps.h"
#include "shaders/composite_ps.h"
#include "shaders/down_ps.h"
#include "shaders/final_ps.h"
#include "shaders/glow_ps.h"
#include "shaders/grain_ps.h"
#include "shaders/ink_ps.h"
#include "shaders/light_ps.h"
#include "shaders/look_ps.h"
#include "shaders/place_ps.h"
#include "shaders/render_ps.h"
#include "shaders/shard_ps.h"
#include "shaders/slope_ps.h"
#include "shaders/streak_ps.h"
#include "shaders/switch_ps.h"
#include "shaders/warp_ps.h"

namespace af2::engine {

namespace {

constexpr size_t kMaxCachePerEffect = 256;	// 個別オブジェクトの文字数の上限の目安。超えたら古い物から捨てる
constexpr size_t kMaxCacheBytesPerEffect = size_t{ 1024 } << 20;  // 1つのエフェクトのキャッシュの上限（1GB）
constexpr size_t kMaxCacheBytesTotal = size_t{ 2048 } << 20;	   // 全エフェクトの合計の上限（2GB。超えたら作り直したエフェクトから古い物を捨てる）

ArrivalCache& cache_slot(EffectData* d, CacheId id) {
	auto& c = d->arrival[id];
	c.last_used = ++d->use_counter;
	return c;
}

// 作り直したキャッシュの大きさを数え、上限を超えたら古い物から捨てる（今の物は残す）。戻り値は全エフェクトの合計バイト数
size_t settle_cache(EffectData* d, ArrivalCache& current) {
	const size_t bytes = (current.packed.data.size() + current.geom_half.size() + current.extra.size()) * sizeof(uint16_t) + field_bytes(current.field) +
						 current.parts.size() * (sizeof(Part) + sizeof(VisibleRange)) + current.shards.shards.size() * sizeof(Shard) +
						 current.grains.size() * sizeof(GrainSite);
	d->set_bytes(current, bytes);
	while (d->arrival.size() > 1 &&
		   (d->arrival.size() > kMaxCachePerEffect || d->cache_bytes > kMaxCacheBytesPerEffect || cache_total_bytes() > kMaxCacheBytesTotal)) {
		auto oldest = d->arrival.end();
		for (auto it = d->arrival.begin(); it != d->arrival.end(); ++it) {
			if (&it->second == &current) continue;
			if (oldest == d->arrival.end() || it->second.last_used < oldest->second.last_used) oldest = it;
		}
		if (oldest == d->arrival.end()) break;
		d->set_bytes(oldest->second, 0);
		d->arrival.erase(oldest);
	}
	return cache_total_bytes();
}

// ログ用：UTF-8 → ワイド文字（日本語の段階名）
std::wstring to_wide(const std::string& s) {
	std::wstring out;
	for (size_t i = 0; i < s.size();) {
		const unsigned char c = static_cast<unsigned char>(s[i]);
		uint32_t cp = c;
		int len = 1;
		if (c >= 0xf0) { cp = c & 0x07; len = 4; }
		else if (c >= 0xe0) { cp = c & 0x0f; len = 3; }
		else if (c >= 0xc0) { cp = c & 0x1f; len = 2; }
		for (int k = 1; k < len && i + k < s.size(); k++) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3f);
		i += static_cast<size_t>(len);
		if (cp >= 0x10000) {
			cp -= 0x10000;
			out += static_cast<wchar_t>(0xd800 + (cp >> 10));
			out += static_cast<wchar_t>(0xdc00 + (cp & 0x3ff));
		} else {
			out += static_cast<wchar_t>(cp);
		}
	}
	return out;
}


// 描画1回の時間の内訳（遅い所を実機のログで見つけるため）。同じ物が続くとうるさいので、間をあけて平均を出す
enum FrameStage { kStageRead = 0, kStageCheck, kStageCalc, kStagePlan, kStageSend, kStageDraw, kStageCount };
struct FrameRecord {
	double ms[kStageCount] = {};
	int drawn = 0, fills = 0;  // 描いた塗り／塗りの数
	bool calculated = false;   // 到達時間を計算し直した
	bool read_back = false;	   // 入力の画像を全部読み戻した
	bool waiting = false;	   // まだ始まっていない（読み戻しも計算もしない）
	bool as_is = false;		   // 塗り終わっていて、元画像のまま
	double t = 0.0, t_full = 0.0;  // 今の先端と、全部塗り終わる先端（px。等速のとき、始点からの道のり）
	bool all_reached = true;	   // どこからも届かない所が無い
};
class FrameStats {
public:
	void add(const FrameRecord& r) {
		using Clock = std::chrono::steady_clock;
		std::lock_guard<std::mutex> lock(mutex_);
		const auto now = Clock::now();
		if (count_ == 0 && lines_ == 0) next_ = now + std::chrono::seconds(5);
		for (int i = 0; i < kStageCount; i++) sum_[i] += r.ms[i];
		drawn_ += r.drawn;
		fills_ += r.fills;
		calculated_ += r.calculated;
		read_back_ += r.read_back;
		waiting_ += r.waiting;
		as_is_ += r.as_is;
		// 塗り終わらない理由を見るため、いちばん進んだフレームを残す
		if (r.t_full > 0.0 && r.t / r.t_full >= t_ / t_full_) {
			t_ = r.t;
			t_full_ = r.t_full;
		}
		all_reached_ = all_reached_ && r.all_reached;
		count_++;
		if (now < next_) return;
		// 計算し直した時間は平均に混ぜない（点を動かしたときなどの重い分と、毎フレームかかる分を分けて見るため）
		const double k = 1.0 / count_;
		double total = 0.0;
		for (int i = 0; i < kStageCount; i++)
			if (i != kStageCalc) total += sum_[i] * k;
		log::verbose(L"描画の平均（%d 回）：%.2f ms（読み戻し=%.2f 確認=%.2f 準備=%.2f 送る=%.2f 描く=%.2f）、全部読み戻した %d 回、ほかに到達時間の計算 %d 回（1回 %.1f ms）、"
				  L"始まる前 %d 回、塗り終わり %d 回、描いた塗り %d / %d、いちばん進んだ先端 %.0f / %.0f、届かない所 %ls",
				  count_, total, sum_[kStageRead] * k, sum_[kStageCheck] * k, sum_[kStagePlan] * k, sum_[kStageSend] * k, sum_[kStageDraw] * k,
				  read_back_, calculated_, calculated_ > 0 ? sum_[kStageCalc] / calculated_ : 0.0, waiting_, as_is_, drawn_, fills_,
				  t_, t_full_, all_reached_ ? L"なし" : L"あり");
		for (double& s : sum_) s = 0.0;
		count_ = drawn_ = fills_ = calculated_ = read_back_ = waiting_ = as_is_ = 0;
		t_ = 0.0;
		t_full_ = 1.0;
		all_reached_ = true;
		next_ = now + (++lines_ < 3 ? std::chrono::seconds(10) : std::chrono::seconds(60));
	}

private:
	std::mutex mutex_;
	double sum_[kStageCount] = {};
	int count_ = 0, drawn_ = 0, fills_ = 0, calculated_ = 0, read_back_ = 0, waiting_ = 0, as_is_ = 0, lines_ = 0;
	double t_ = 0.0, t_full_ = 1.0;
	bool all_reached_ = true;
	std::chrono::steady_clock::time_point next_;
};
FrameStats g_frame_stats;

// 段階ごとの時間を測る
class StageTimer {
public:
	explicit StageTimer(FrameRecord& r) : record_(r), start_(std::chrono::steady_clock::now()) {}
	void end(FrameStage stage) {
		const auto now = std::chrono::steady_clock::now();
		record_.ms[stage] += std::chrono::duration<double, std::milli>(now - start_).count();
		start_ = now;
	}

private:
	FrameRecord& record_;
	std::chrono::steady_clock::time_point start_;
};

// 形の外の T を延ばす距離（px）。拡大する塗りと、先端のゆがみで使う。
// 段階にする（拡大を動かしても、毎フレーム作り直さないように）：16, 32, 64, … px
double extend_distance(const Settings& s) {
	double need = s.warp.amount;
	for (int k = 0; k < s.fill_count; k++)
		if (!s.fills[k].keep_shape) need = std::max(need, s.fills[k].grow);
	if (need <= 0.0) return 0.0;
	double px = 16.0;
	while (px < need + 2.0) px *= 2.0;
	return px;
}

// かたまりの分け方か順番に、元画像の色を使う（S16）
bool use_part_color(const Settings& s) {
	return s.parts_on && (s.part_split != ui::kSplitApart || s.part_order == ui::kPartBright || s.part_order == ui::kPartDark);
}

// 入力の画像と設定から T を用意する（同じ物があれば使い回す）。計算できないときは nullptr
// soft_px：進行度100%の t = T の最大 + これ（動きの跡で使う）
ArrivalCache* update_arrival(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s, const FrameClock& clock, const std::function<double(double)>& sec_to_t,
							 double soft_px, double delay_sec, int w, int h, FrameRecord& record, StageTimer& timer) {
	// 読み戻し用のメモリは使い回す（毎フレーム作ると、0で埋める時間がかかる）
	static thread_local std::vector<PIXEL_RGBA> t_pixels;
	static thread_local std::vector<uint8_t> t_alpha;
	std::vector<PIXEL_RGBA>& pixels = t_pixels;	 // thread_local を毎回引かないように、参照で持つ
	std::vector<uint8_t>& alpha8 = t_alpha;
	const bool need_color = s.source == ui::kSourceBrightness || s.map_flow || s.map_image || s.wall_mode != ui::kWallNone || use_part_color(s);
	const size_t n_px = static_cast<size_t>(w) * static_cast<size_t>(h);
	timer.end(kStagePlan);
	ArrivalCache& c = cache_slot(d, CacheId{ v->object->id, v->object->index });
	// 入力の画像が前と同じなら読み戻さない（要るのは、計算し直すときだけ）
	bool loaded = false;
	int peak8 = 255;  // 形の見分けで「1」とするアルファ。ふつうは 255。全体が半分より薄い画像だけ、いちばん濃い所の値
	auto load_input = [&]() {
		if (loaded) return;
		readback::read_input(v, w, h, need_color, pixels, alpha8);
		const int most = *std::max_element(alpha8.begin(), alpha8.end());
		peak8 = most >= 128 ? 255 : std::max(most, 1);
		loaded = true;
	};
	readback::InputState& input = c.input;
	bool fresh = false;
	if (!readback::input_unchanged(v, w, h, need_color, input, fresh)) {
		load_input();
		input.alpha_hash = hash_bytes(alpha8.data(), n_px, 0);
		input.color_hash = need_color ? hash_bytes(pixels.data(), n_px * sizeof(PIXEL_RGBA), 0) : 0;
		input.valid = fresh;
	}
	record.read_back = loaded;
	timer.end(kStageRead);
	Hasher hf(3);	// 始点に関係しない所（形・境界・橋・速度マップ）
	Hasher hs(2);	// 始点
	hf.add(w);
	hf.add(h);
	hf.add(input.alpha_hash);
	hf.add(s.border);
	hs.add(s.source);
	ImageF layer_value;
	// 別のレイヤーの置き方（S15）
	Placement source_place, map_place, bridge_place;
	auto place_of = [&](int layer, Placement& place) {
		if (layer > 0 && s.layer_place == ui::kPlaceScreen) layer_placement(v, d, layer, place);
	};
	// 始点と速度マップの移動（動きの跡。S15・S17）。動く設定は、今の値をキーに入れない（毎フレーム計算し直さないように）
	const Motion motion = read_motion(v, d, s, clock, sec_to_t, delay_sec);
	if (motion.ratio) hs.add(soft_px);
	hs.add(source_motion_hash(motion));
	const bool moving_seed = !motion.seeds.empty();
	if (!motion.trails.empty()) {
		// 点は、上のキーに全部入っている
	} else if (s.source == ui::kSourcePoints) {
		hs.add(s.point_count);
		for (int k = 0; k < s.point_count; k++) {
			const auto& p = s.points[k];
			hs.add(p.x);
			hs.add(p.y);
			hs.add(p.radius);
			hs.add(sec_to_t(p.delay));
		}
	} else if (s.source == ui::kSourceNoise) {
		const auto& n = s.noise;  // 構造体の隙間を混ぜないよう、1つずつ足す
		if (!moving_seed) {
			for (double x : { n.duration, n.evolution, n.scale, n.offset_x, n.offset_y, n.contrast }) hs.add(x);
			hs.add(n.complexity);
			hs.add(n.seed);
		}
		hs.add(s.drive);
		hs.add(s.speed);
		if (s.drive == ui::kDriveSpeed) hs.add_bytes(d->speed.key.data(), d->speed.key.size());	 // 秒 → t の表
	} else if (s.source == ui::kSourceEdge) {
		hs.add(s.edge_kind);
		if (s.edge_kind == ui::kEdgeDirection && !moving_seed) hs.add(s.edge_angle);
	} else if (s.source == ui::kSourceBrightness) {
		hs.add(s.value_channel);
		if (!moving_seed) {
			hs.add(s.value_duration);
			hs.add(s.value_contrast);
		}
		hs.add(s.value_invert);
		hs.add(s.drive);
		hs.add(s.speed);
		if (s.drive == ui::kDriveSpeed) hs.add_bytes(d->speed.key.data(), d->speed.key.size());
		hs.add(input.color_hash);  // 色を使う
	} else {
		hs.add(s.layer);
		hs.add(s.layer_channel);
		uint64_t layer_hash = 0;
		const bool trail = !motion.source_poses.empty();
		if (!trail) place_of(s.layer, source_place);
		const bool ok = s.layer > 0 && read_layer(v, d, kLayerSource, s.layer, s.layer_channel, source_place, trail, layer_value, layer_hash);
		hs.add(ok);
		hs.add(layer_hash);
	}
	// 速度マップ
	// 確認表示用の画像は、表示するときだけ作る
	const bool need_view = s.view == ui::kViewSpeedMap || s.view == ui::kViewBorders || s.composite == ui::kCompositeSpeedMap;
	hf.add(need_view);
	hf.add(map_motion_hash(motion));
	if (motion.influence.empty()) hf.add(s.map_influence);
	hf.add(s.map_border);
	hf.add(s.map_flow);
	hf.add(s.map_turbulence);
	if (s.map_border && (!motion.move_border || need_view)) {
		hf.add(s.border_slow.blur);
		hf.add(s.border_slow.erode);
	}
	if (s.map_flow && (!motion.move_flow || need_view)) {
		const auto& f = s.flow;
		hf.add(f.outline);
		hf.add(f.threshold);
		hf.add(f.smoothness);
		hf.add(f.lines);
		hf.add(f.line_width);
		hf.add(f.inset);
		hf.add(f.softness);
		hf.add(f.invert);
	}
	if (s.map_flow && s.flow.outline == Outline::Edges) hf.add(input.color_hash);  // 輝度も使う
	if (s.map_turbulence && (motion.turbulence.empty() || need_view)) {
		const auto& t = s.turbulence;
		hf.add(t.complexity);
		hf.add(t.evolution);
		hf.add(t.scale);
		hf.add(t.brightness);
		hf.add(t.contrast);
		hf.add(t.seed);
	}
	// 元画像の明るさ・色を速度マップに（S9）と、線画の線（S9）。どちらも色を使う
	hf.add(s.map_image);
	if (s.map_image) hf.add(s.map_image_channel);
	hf.add(s.wall_mode);
	if (s.wall_mode != ui::kWallNone) hf.add(s.wall_threshold);
	if (s.map_image || s.wall_mode != ui::kWallNone) hf.add(input.color_hash);
	// 輪郭を先に（S10）：帯は形の結果、中の開始は始点から先の結果
	hf.add(s.outline_first);
	if (s.outline_first) {
		hf.add(s.outline_width);
		hs.add(s.outline_inner);
	}
	// 形の外の T を延ばす距離
	const double extend_px = extend_distance(s);
	hf.add(extend_px);
	// 形の距離は、拡大縮小を使う塗り・ゆがみ・水彩・つやがあるときだけ作って送る
	bool need_geom = extend_px > 0.0 || s.water.amount > 0.0 || s.gloss.amount > 0.0;
	for (int k = 0; k < s.fill_count; k++)
		if (s.fills[k].grow < 0.0) need_geom = true;
	hf.add(need_geom);
	const bool need_soft_edge = s.water.amount > 0.0 || s.gloss.amount > 0.0;
	hf.add(need_soft_edge);
	// 計算解像度（1/2・等倍・2倍）。T は出力の px に直すので、速度の意味は変わらない
	const double calc_scale = s.resolution == ui::kResHalf ? 0.5 : s.resolution == ui::kResDouble ? 2.0 : 1.0;
	hf.add(calc_scale);
	// 境界とブリッジ
	hf.add(s.border_expand);
	// かたまりごと（S12）：自動ブリッジの代わりに、まとめる距離までをつなぐ
	hf.add(s.parts_on);
	const bool part_color = use_part_color(s), by_color = s.parts_on && s.part_split != ui::kSplitApart;
	hf.add(part_color);
	if (part_color) hf.add(input.color_hash);
	if (by_color) {
		// 色ごと（S16）：触れている色どうしを分ける
		hf.add(s.part_split);
		hf.add(s.part_color);
		hf.add(s.part_min);
	} else if (s.parts_on) {
		hf.add(s.part_gap);
	} else {
		hf.add(s.bridge_auto);
		if (s.bridge_auto) hf.add(s.bridge_max_distance);
	}
	hf.add(s.bridge_thickness);
	hf.add(s.bridge_lines);
	if (s.bridge_lines) {
		hf.add(s.line_count);
		for (int i = 0; i < s.line_count; i++) {
			hf.add(s.lines[i].x0);
			hf.add(s.lines[i].y0);
			hf.add(s.lines[i].x1);
			hf.add(s.lines[i].y1);
		}
	}
	ImageF bridge_layer_value;
	hf.add(s.bridge_layer);
	if (s.bridge_layer > 0) {
		uint64_t h2 = 0;
		place_of(s.bridge_layer, bridge_place);
		const bool ok = read_layer(v, d, kLayerBridge, s.bridge_layer, s.bridge_channel, bridge_place, false, bridge_layer_value, h2);
		hf.add(ok);
		hf.add(h2);
		hf.add(s.bridge_channel);
	}
	ImageF map_layer_value;
	hf.add(s.map_layer);
	if (s.map_layer > 0) {
		uint64_t h2 = 0;
		const bool trail = !motion.map_poses.empty();
		if (!trail || need_view) place_of(s.map_layer, map_place);
		const bool ok = read_layer(v, d, kLayerSpeedMap, s.map_layer, s.map_channel, map_place, trail, map_layer_value, h2);
		hf.add(ok);
		hf.add(h2);
		hf.add(s.map_channel);
	}
	// A に入れる物：かたまりごとのときは番号、始点の表示だけは始点の強さ
	const bool pack_parts = s.parts_on && s.view != ui::kViewSeeds;
	hs.add(pack_parts);
	// 手描き・かけら（S15）
	hs.add(s.stroke.on);
	if (s.stroke.on) {
		const auto& p = s.stroke.params;
		for (double x : { p.width, p.gap, p.angle_deg, p.rough, p.grain }) hs.add(x);
		hs.add(p.seed);
	}
	hs.add(s.shard.size);
	if (s.shard.size > 0.0) {
		hs.add(s.shard.shape);
		hs.add(s.shard.width);
		hs.add(s.shard.vary);
		hs.add(s.shard.seed);
	}
	const uint64_t field_key = hf.value();
	hs.add(field_key);
	const uint64_t key = hs.value();

	timer.end(kStageCheck);
	// 粒が出る所（S15）。粒の設定だけを変えたときは、T を使い回す
	auto with_grains = [&]() {
		if (!(s.grain.amount > 0.0)) return &c;
		Hasher hg(7);
		hg.add(key);
		hg.add(s.grain.amount);
		hg.add(s.grain.size);
		hg.add(s.grain.seed);
		if (c.grain_key == hg.value()) return &c;
		load_input();
		auto t_of = [&](size_t i) { return unpack_arrival_t(c.packed, i); };
		auto part_of = [&](size_t i) { return pack_parts ? static_cast<int>(c.packed.data[i * 4 + 3]) - 0x3c00 : 0; };
		grain_sites(alpha8.data(), w, h, t_of, part_of, s.grain, c.grains, (peak8 + 1) / 2);
		c.grain_key = hg.value();
		return &c;
	};
	if (c.valid && c.key == key && c.width == w && c.height == h) return with_grains();

	// 始点だけ変わった（点を動かした等）なら、途中の結果を使い回して FMM から先だけ計算する
	const bool reuse_field = c.field_valid && c.field_key == field_key && c.field.width == w && c.field.height == h;
	load_input();
	const auto start = std::chrono::steady_clock::now();
	ArrivalInput in;
	in.alpha = ImageF(w, h);
	const float per_peak = 1.0f / static_cast<float>(peak8);
	for (size_t i = 0; i < alpha8.size(); i++) in.alpha.pixels[i] = alpha8[i] * per_peak;
	in.alpha_peak = peak8 / 255.0;
	if (s.map_flow && !reuse_field) {
		in.luma = ImageF(w, h);
		for (size_t i = 0; i < pixels.size(); i++) {
			const auto& p = pixels[i];
			in.luma.pixels[i] = (0.299f * p.r + 0.587f * p.g + 0.114f * p.b) / 255.0f * (p.a / 255.0f);
		}
	}
	in.border = s.border;
	in.border_expand = s.border_expand;
	in.bridge_auto = s.bridge_auto;
	in.bridge_max_distance = s.bridge_max_distance;
	in.bridge_thickness = s.bridge_thickness;
	if (s.bridge_lines) {
		for (int i = 0; i < s.line_count; i++) {
			const auto& l = s.lines[i];
			in.bridge_lines.push_back(Segment{ l.x0 + w * 0.5, l.y0 + h * 0.5, l.x1 + w * 0.5, l.y1 + h * 0.5 });
		}
	}
	auto placed = [&](ImageF& value, const Placement& place, float outside) {
		return place.on && !value.empty() ? place_value(value, place, w, h, outside, threads_for_pixels(static_cast<long long>(w) * h)) : std::move(value);
	};
	in.bridge_layer = placed(bridge_layer_value, bridge_place, 0.0f);
	in.map_border = s.map_border;
	in.map_flow = s.map_flow;
	in.map_turbulence = s.map_turbulence;
	in.border_slow = s.border_slow;
	in.flow = s.flow;
	in.turbulence = s.turbulence;
	if (motion.map_poses.empty()) {
		in.map_layer = placed(map_layer_value, map_place, 1.0f);
	} else {
		in.map_layer = std::move(map_layer_value);
		in.map_poses = motion.map_poses;
		in.map_place = map_place;
	}
	in.map_influence = s.map_influence;
	in.source = s.source == ui::kSourcePoints		? SourceKind::Points
				: s.source == ui::kSourceNoise		? SourceKind::Noise
				: s.source == ui::kSourceEdge		? SourceKind::Edge
				: s.source == ui::kSourceBrightness ? SourceKind::Brightness
													: SourceKind::Layer;
	// 元画像の色の値（アルファで割っていない色。透明な所は使わない）
	auto own_channel = [&](int channel) {
		ImageF img(w, h);
		for (size_t i = 0; i < pixels.size(); i++) {
			const auto& p = pixels[i];
			img.pixels[i] = channel_value(p.r, p.g, p.b, p.a, static_cast<ColorChannel>(channel), false);
		}
		return img;
	};
	if (s.source == ui::kSourceBrightness) {
		in.source_value = own_channel(s.value_channel);
		in.value_duration = s.value_duration;
		in.value_contrast = s.value_contrast;
		in.value_invert = s.value_invert;
	}
	in.outline_first = s.outline_first;
	in.outline_width = s.outline_width;
	in.outline_inner = s.outline_inner;
	in.edge_mode = s.edge_kind == ui::kEdgeOutline ? EdgeMode::Outline : EdgeMode::Direction;
	in.edge_angle = s.edge_angle;
	// 形だけで決まる入力（色の速度マップ・線画の線）は、形を使い回すときは作らない（線は field に残してある）
	if (s.map_image && !reuse_field) in.map_image = own_channel(s.map_image_channel);
	if (s.wall_mode != ui::kWallNone && !reuse_field)
		in.wall = line_walls(in.alpha, own_channel(ui::kChannelLuma), s.wall_mode == ui::kWallDark, s.wall_threshold);
	in.split_parts = s.parts_on;
	in.part_gap = s.part_gap;
	in.part_split = static_cast<PartSplit>(by_color ? s.part_split : ui::kSplitApart);
	in.part_color = s.part_color;
	in.part_min_area = s.part_min * s.part_min;
	if (part_color && !reuse_field) {
		in.color = Image<uint32_t>(w, h);
		for (size_t i = 0; i < pixels.size(); i++)
			in.color.pixels[i] = static_cast<uint32_t>(pixels[i].r) << 16 | static_cast<uint32_t>(pixels[i].g) << 8 | pixels[i].b;
	}
	in.pack_parts = pack_parts;
	for (int k = 0; k < s.point_count; k++) {
		const auto& p = s.points[k];
		// かたまりごとのときは、かたまりの中心からの位置
		in.points.push_back(Source{ p.x + (s.parts_on ? 0.0 : w * 0.5), p.y + (s.parts_on ? 0.0 : h * 0.5), p.radius, sec_to_t(p.delay) });
	}
	in.noise = s.noise;
	in.sec_to_t = sec_to_t;
	if (motion.source_poses.empty()) {
		in.layer_value = placed(layer_value, source_place, 0.0f);
	} else {
		in.layer_value = std::move(layer_value);
		in.source_poses = motion.source_poses;
	}
	in.seed_frames = motion.seeds;
	// 動きの跡（S15）。点の位置は、上の points と同じ座標
	for (const Trail& frames : motion.trails) {
		in.trails.push_back(connect_trail(frames));
		if (!s.parts_on)
			for (TrailPoint& q : in.trails.back()) {
				q.x += w * 0.5;
				q.y += h * 0.5;
			}
	}
	in.turbulence_frames = motion.turbulence;
	in.map_frames = motion.maps;
	in.move_border = motion.move_border;
	in.move_flow = motion.move_flow;
	in.influence_frames = motion.influence;
	in.trail_ratio = motion.ratio;
	in.trail_soft = soft_px + (s.shard.size > 0.0 ? s.shard.vary * s.shard.width : 0.0);
	in.stroke_on = s.stroke.on;
	in.stroke = s.stroke.params;
	in.shard = s.shard;
	in.extend_px = extend_px;
	in.need_geom = need_geom;
	in.need_soft_edge = need_soft_edge;
	in.need_view = need_view;
	in.scale = calc_scale;

	ArrivalOutput out;
	try {
		if (!reuse_field) {
			c.field_valid = false;
			compute_field(in, c.field, threads_for_pixels(static_cast<long long>(w) * h));
			c.field_key = field_key;
			c.field_valid = true;
		}
		compute_from_field(in, c.field, out, threads_for_pixels(static_cast<long long>(w) * h));
	} catch (const std::exception&) {
		// メモリ不足やスレッドを作れないとき。例外をAviUtl2に返さない
		log::warn(L"到達時間を計算できない（メモリ不足など）：%dx%d", w, h);
		c.valid = false;
		c.field_valid = false;
		return nullptr;
	}
	c.packed = std::move(out.packed);
	c.visible = out.visible;
	c.parts = std::move(out.parts);
	c.part_visible = std::move(out.part_visible);
	c.geom_half = std::move(out.geom_half);
	c.full = std::move(out.full);
	c.shards = std::move(out.shards);
	c.extra = std::move(out.extra);
	c.extra_gpu.reset();
	c.packed_gpu.reset();
	c.geom_gpu.reset();
	c.key = key;
	c.width = w;
	c.height = h;
	c.valid = true;
	const size_t total = settle_cache(d, c);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	const wchar_t* kind = s.source == ui::kSourcePoints		  ? L"点"
						  : s.source == ui::kSourceNoise	  ? L"ノイズ"
						  : s.source == ui::kSourceEdge		  ? L"辺"
						  : s.source == ui::kSourceBrightness ? L"明るさ"
															  : L"レイヤー";
	log::verbose(L"到達時間を計算%ls：%dx%d 始点=%ls%ls 形=%d 橋=%d%ls 線=%d 届いた=%d px Tの最大=%.1f 個別=%d %.1f ms",
			  reuse_field ? L"（始点から先だけ）" : L"", w, h, kind, out.moved ? L"（透明な点を近い所へ動かした）" : L"",
			  c.field.bridges.components, c.field.bridges.bridges,
			  s.parts_on ? (L" かたまり=" + std::to_wstring(c.parts.size())).c_str() : L"",
			  s.bridge_lines ? s.line_count : 0, out.fmm.known, out.fmm.t_max, v->object->index, ms);
	// 段階ごとの時間（S8の計測用）とキャッシュの量
	std::wstring detail;
	std::vector<std::pair<std::string, double>> all = reuse_field ? out.timings : c.field.timings;
	if (!reuse_field) all.insert(all.end(), out.timings.begin(), out.timings.end());
	for (const auto& [name, t] : all) {
		wchar_t buf[96];
		std::swprintf(buf, 96, L" %ls=%.1f", to_wide(name).c_str(), t);
		detail += buf;
	}
	log::verbose(L"  内訳(ms):%ls / キャッシュ %zu 個 %.1f MB（全体 %.1f MB）", detail.c_str(), d->arrival.size(),
			  d->cache_bytes / 1048576.0, total / 1048576.0);
	record.calculated = true;
	with_grains();
	timer.end(kStageCalc);
	return &c;
}

// light_ps.hlsl の cbuffer と同じ並び（S13）
struct LightParams {
	float t_now, t_scale;
	int part_on, front_count;
	float wob_amp, wob_size, wob_time;
	uint32_t wob_seed;
	float bleed, bleed_size;
	uint32_t bleed_seed;
	int tint_mode;
	float tint[3], core_px;
	float tail_px, spark, spark_size, spark_time;
	uint32_t spark_seed;
	int front_row, unused[2];
	float fronts[kMaxBands][4];
};
static_assert(sizeof(LightParams) == 96 + kMaxBands * 16, "constant buffer size");

// 光る元 light から、3段のにじみと光の筋を作り、仕上げた絵 image の上に足して out に書く。
// 広いにじみほど小さい画像でぼかす（1/2〜1/8。元を平均しながら縮めるので、細い芯も消えない）
// run：シェーダーを動かす関数。made：あとで解放する画像の名前
template <typename Run>
bool add_light(FILTER_PROC_VIDEO* v, const Settings& s, std::vector<LPCWSTR>& made, Run&& run, LPCWSTR image, LPCWSTR light, LPCWSTR src, LPCWSTR none,
			   LPCWSTR out, int w, int h) {
	struct Mip {
		LPCWSTR name;
		int scale;
	};
	auto create = [&](LPCWSTR name, int scale) {
		v->create_image_resource(name, nullptr, (w + scale - 1) / scale, (h + scale - 1) / scale);
		made.push_back(name);
		return name;
	};
	static const LPCWSTR kDown[4] = { nullptr, L"resource:af2_light_d2", L"resource:af2_light_d4", L"resource:af2_light_d8" };
	static const LPCWSTR kTemp[4] = { L"resource:af2_light_t1", L"resource:af2_light_t2", L"resource:af2_light_t4", L"resource:af2_light_t8" };
	bool temp_made[4] = {}, ok = true;
	// 光る元を縮めた物（1/2、1/4、1/8）。使う大きさまで作る
	int downs = 0;
	auto source_at = [&](int level) {
		for (; downs < level && ok; downs++) {
			LPCWSTR res[] = { downs == 0 ? light : kDown[downs] };
			ok = run(g_down_ps, static_cast<int>(sizeof(g_down_ps)), create(kDown[downs + 1], 2 << downs), res, 1, nullptr, 0, L"先端の光（縮小）");
		}
		return Mip{ level == 0 ? light : kDown[level], 1 << level };
	};
	struct BlurParams {
		int dir[2];
		float sigma, stride;
		int taps, keep_shape, unused[2];
	};
	// 元の大きさで半径 r px のぼかし。元を縮めた物から直接ぼかす
	auto blurred = [&](LPCWSTR name, double r) {
		int level = 0;
		while (level < 3 && r / (2 << level) >= 9.0) level++;
		const Mip from = source_at(level);
		if (!temp_made[level]) create(kTemp[level], from.scale);
		temp_made[level] = true;
		const double px = std::max(r / from.scale, 1.0);
		BlurParams bp{};
		bp.sigma = static_cast<float>(px / 3.0);
		bp.taps = std::clamp(static_cast<int>(std::ceil(px)), 1, 64);
		bp.stride = static_cast<float>(px / bp.taps);
		bp.dir[0] = 1;
		LPCWSTR r0[] = { from.name, none };
		ok = ok && run(g_blur_ps, static_cast<int>(sizeof(g_blur_ps)), kTemp[level], r0, 2, &bp, static_cast<int>(sizeof(bp)), L"先端の光（ぼかし）");
		bp.dir[0] = 0;
		bp.dir[1] = 1;
		LPCWSTR r1[] = { kTemp[level], none };
		ok = ok && run(g_blur_ps, static_cast<int>(sizeof(g_blur_ps)), create(name, from.scale), r1, 2, &bp, static_cast<int>(sizeof(bp)), L"先端の光（ぼかし）");
		return Mip{ name, from.scale };
	};
	const double radius[3] = { s.light.spread * 0.18, s.light.spread * 0.48, s.light.spread };
	const Mip halo[3] = { blurred(L"resource:af2_light_near", radius[0]), blurred(L"resource:af2_light_mid", radius[1]),
						  blurred(L"resource:af2_light_far", radius[2]) };
	Mip streak{ none, 1 };
	if (s.light.streak > 0.0) {
		const Mip from = source_at(s.light.streak_length > 200.0 ? 2 : 1);
		struct {
			float len, angle;
			int lines, unused;
		} p{ static_cast<float>(s.light.streak_length / from.scale), static_cast<float>(s.light.streak_angle * 3.14159265358979323846 / 180.0),
			 s.light.streak_lines, 0 };
		streak = Mip{ create(L"resource:af2_light_streak", from.scale), from.scale };
		LPCWSTR res[] = { from.name };
		ok = ok && run(g_streak_ps, static_cast<int>(sizeof(g_streak_ps)), streak.name, res, 1, &p, static_cast<int>(sizeof(p)), L"光の筋");
	}
	struct {
		float core[3], strength;
		float gain[4], scale[4];
		float spill, unused[3];
	} gp{};
	static_assert(sizeof(gp) == 64, "constant buffer size");
	gp.core[0] = s.light.core.r / 255.0f;
	gp.core[1] = s.light.core.g / 255.0f;
	gp.core[2] = s.light.core.b / 255.0f;
	gp.strength = static_cast<float>(s.light.amount);
	// 細い線をぼかすと、広いほど暗くなる（線の太さ ÷（標準偏差 × √2π））。それを戻し、広がりを変えても明るさが変わらないようにする
	const double line = s.light.width * 0.886 + 0.28 * s.light.tail / 4.0;
	const double level[3] = { 0.70, 0.50, 0.36 };
	for (int i = 0; i < 3; i++) {
		const double peak = std::min(line / (radius[i] / 3.0 * 2.5066), 1.0);
		gp.gain[i] = static_cast<float>(level[i] / peak);
		gp.scale[i] = static_cast<float>(halo[i].scale);
	}
	gp.gain[3] = static_cast<float>(s.light.streak * 0.35 * streak.scale);
	gp.scale[3] = static_cast<float>(streak.scale);
	gp.spill = static_cast<float>(s.light.spill);
	LPCWSTR res[] = { image, light, halo[0].name, halo[1].name, halo[2].name, streak.name, src };
	return ok && run(g_glow_ps, static_cast<int>(sizeof(g_glow_ps)), out, res, 7, &gp, static_cast<int>(sizeof(gp)), L"先端の光");
}

} // namespace

bool render(FILTER_PROC_VIDEO* v, const SwitchImage& next) {
	auto* d = static_cast<EffectData*>(v->userdata);
	if (!d) return false;
	int w = 0, h = 0;
	if (!v->get_image_resource_size(L"object", &w, &h) || w <= 0 || h <= 0) return false;
	const Settings s = read_settings();
	std::lock_guard<std::mutex> lock(d->mutex);
	FrameRecord record;
	record.fills = s.fill_count;
	StageTimer timer(record);
	// 作った画像は、どこで終わっても解放する
	struct Made {
		FILTER_PROC_VIDEO* v;
		std::vector<LPCWSTR> names;
		void add(LPCWSTR name) { names.push_back(name); }
		~Made() {
			for (LPCWSTR n : names) v->release_image_resource(n);
		}
	} made{ v, {} };
	auto run = [&](const BYTE* code, int size, LPCWSTR target, LPCWSTR* res, int n, void* params, int params_size, const wchar_t* what) {
		const bool done = v->exec_pixelshader_data(code, size, target, res, n, params, params_size, nullptr, nullptr);
		if (!done) log::warn(L"描画：シェーダーの実行に失敗（%ls）", what);
		return done;
	};
	auto create = [&](LPCWSTR name) {
		v->create_image_resource(name, nullptr, w, h);
		made.add(name);
	};
	// 別のレイヤーの画像 raw（lw×lh）を、この画像の大きさに置き直して target に描く（S15）
	auto place_image = [&](LPCWSTR raw, int lw, int lh, const Placement& place, bool tile, LPCWSTR target) {
		struct {
			float m[4], x, y;
			int tile, samples;
		} pp{};
		static_assert(sizeof(pp) == 32, "constant buffer size");
		for (int i = 0; i < 4; i++) pp.m[i] = static_cast<float>(place.m[i]);
		// 中心からの位置で書いた式を、左上からの位置に直す（中心を合わせるときは、整数のずれにする）
		pp.x = static_cast<float>(place.on ? place.x + lw * 0.5 - (place.m[0] * w + place.m[1] * h) * 0.5 : lw / 2 - w / 2);
		pp.y = static_cast<float>(place.on ? place.y + lh * 0.5 - (place.m[2] * w + place.m[3] * h) * 0.5 : lh / 2 - h / 2);
		pp.tile = tile ? 1 : 0;
		pp.samples = placement_samples(place);
		LPCWSTR res[] = { raw };
		return run(g_place_ps, static_cast<int>(sizeof(g_place_ps)), target, res, 1, &pp, static_cast<int>(sizeof(pp)), L"別レイヤー");
	};
	const LPCWSTR kBefore = L"resource:af2_before", kNext = L"resource:af2_next";
	// 途中でやめたときは、"object" を元の絵に戻す（合わせた形のまま出さない）
	struct Restore {
		FILTER_PROC_VIDEO* v;
		LPCWSTR from;
		~Restore() {
			if (from) v->copy_image_resource(L"object", from);
		}
	} restore{ v, nullptr };
	if (next.on) {
		// 絵の切りかえ（S15）：元の絵を写しておき、"object" は「元の絵と次の絵を合わせた形」にする。塗りはその上を進む
		if (!v->copy_image_resource(kBefore, L"object")) return false;
		made.add(kBefore);
		restore.from = kBefore;
		create(kNext);
		LPCWSTR res[] = { kBefore, kNext };
		if (!place_image(kNextRaw, next.width, next.height, next.place, false, kNext) ||
			!run(g_switch_ps, static_cast<int>(sizeof(g_switch_ps)), L"object", res, 2, nullptr, 0, L"絵の切りかえ"))
			return false;
	}

	// 1. 速度の表と、秒を t に直す関数（進行度・時間では「速度」欄の値で直す。決定事項）
	// 速度の表は速度モードだけで使う（進行度モードでは作らない。個別オブジェクトでパーツごとにトラックを読まないように）
	static const SpeedTable kNoTable;
	const SpeedTable& table = s.drive == ui::kDriveSpeed ? speed_table(v, d, s) : kNoTable;
	auto sec_to_t = [&](double sec) { return s.drive == ui::kDriveSpeed ? table.t_at_sec(sec) : sec * s.speed; };
	const FrameClock clock = make_clock(v, d, s, table);
	// オブジェクト毎の遅延：個別オブジェクトの順位（順番の設定。S9）× 遅延 だけ時間を遅らせて t を読む（Tは変わらない）
	const auto* obj = v->object;
	const double rank = obj->num > 1 ? char_rank(std::max(obj->index, 0), obj->num, static_cast<CharOrder>(s.char_order), s.char_seed) : 0.0;
	const double delay_sec = rank * s.char_delay;

	// 2. 入力のアルファ（と別レイヤー）→ キー → T
	// まだ始まっていない（1フレーム目、進行度0%、オブジェクト毎の遅延で待っている）なら、読み戻しも計算もしない
	const bool result_view = s.view == ui::kViewResult;
	const bool part_on = s.parts_on && s.view != ui::kViewSeeds;
	const bool map_base = s.composite == ui::kCompositeSpeedMap && s.output == ui::kOutputResult;
	// 退場（S16）の最後のフレームは、何も塗らない（巻き戻しは、1フレーム目と同じ絵になる）。
	// 絵の切りかえで元の絵を消すときは、どこまで消えたかを描くので、いつもと同じように計算する
	const bool at_end = result_view && s.exit.kind != ui::kExitNone && clock.clip_sec > 0.0 && clock.frame_sec >= clock.clip_sec - 1e-9 &&
						!(next.on && s.exit.kind == ui::kExitFollow && s.switch_base == ui::kSwitchErase);
	const bool waiting = result_view && !map_base && (at_end || (!part_on && clock.now(delay_sec, 1e9, 0.0).t <= 0.0));
	// 進行度100%の t：見えている所の T の最大に、先端が柔らかい分（網点の幅・縁のぼかし・ゆらぎ・アンチエイリアス）と、
	// 先端の後ろで変わり続ける分（ゆがみ・水彩のたまり・つやの丸み・光の尾・かけらの動き・手描きのすき間）を足す。
	// 足さないと、100%になった瞬間に残りの網点などが一気に埋まる（実機の動画。個別オブジェクトのパーツごとにカクつく）
	const double shift_px = s.wobble_amount + s.water.bleed;  // 先端を前後にずらす量
	const double ink_px = s.stroke.on && s.stroke.settle ? std::max((w + h) * 0.16, 30.0) : 0.0;	 // 手描きのすき間が埋まり終わるまで
	const double settle_px = std::max({ s.warp.amount > 0.0 ? s.warp.width : 0.0, s.water.amount > 0.0 ? s.water.pool * 2.5 : 0.0,
										s.gloss.amount > 0.0 ? s.gloss.round : 0.0, s.light.amount > 0.0 ? s.light.reach() : 0.0,
										s.shard.size > 0.0 ? s.shard.width : 0.0, ink_px });
	const double soft_px = std::max(s.tip.width + s.edge_blur * 0.5, settle_px) + shift_px + 0.5;
	static const ArrivalCache kNoArrival;
	const ArrivalCache* found = &kNoArrival;
	ArrivalCache* cache = nullptr;
	if (!waiting) {
		cache = update_arrival(v, d, s, clock, sec_to_t, soft_px, delay_sec, w, h, record, timer);
		if (!cache) return false;
		found = cache;
	}
	const ArrivalCache& c = *found;

	// 3. 今の t
	// 動きの跡（S15）を割合で解いたときは、解いた時の「100%の t」に合わせる（跡の時刻と、今の t がずれないように）
	auto full_of = [&](const VisibleRange& visible, size_t p) {
		const double full = static_cast<double>(visible.t_max) + soft_px;
		return c.full.empty() ? full : std::max(full, c.full[std::min(p, c.full.size() - 1)]);
	};
	// かたまりごと（S12）は、かたまりの順位 × 遅延だけさらに遅れる。使わないときは時計が1つ
	struct PartNow {
		Now now;
		double full = 0.0;	// 進行度100%の t
		VisibleRange visible;
	};
	std::vector<PartNow> clocks;
	std::vector<double> ranks(1, 0.0);	// かたまりの順位
	double last_rank = 0.0;
	if (part_on && !c.part_visible.empty()) {
		ranks = part_ranks(c.parts, static_cast<PartOrder>(s.part_order), s.part_seed, w, h);
		last_rank = *std::max_element(ranks.begin(), ranks.end());
		for (size_t p = 0; p < c.parts.size(); p++) {
			PartNow n;
			n.visible = c.part_visible[p];
			n.full = full_of(n.visible, p);
			n.now = clock.now(delay_sec + ranks[p] * s.part_delay, n.full, last_rank * s.part_delay);
			clocks.push_back(n);
		}
	} else {
		PartNow n;
		n.visible = c.visible;
		n.full = full_of(c.visible, 0);
		n.now = clock.now(delay_sec, n.full, 0.0);
		clocks.push_back(n);
	}
	const Now now = clocks[0].now;	// かたまりごとでないときの今
	double t_full = full_of(c.visible, 0);
	for (const PartNow& n : clocks) t_full = std::max(t_full, n.full);
	const bool started = !at_end && std::any_of(clocks.begin(), clocks.end(), [](const PartNow& n) { return n.now.t > 0.0; });
	record.t = now.t;
	record.t_full = clocks[0].full;
	record.all_reached = c.visible.all_reached;
	// 全部のかたまりで、先端が soft px より先まで通り過ぎたか
	auto passed = [&](double soft) {
		return std::all_of(clocks.begin(), clocks.end(), [&](const PartNow& n) {
			return bands_full({ Band{ static_cast<float>(n.now.t), -1e30f } }, n.visible, soft);
		});
	};

	// 退場（S16）：通った順に消す先端の t を、塗りとかたまりごとに決める（巻き戻しは、clock が時刻を戻している）。
	// あとから出た塗りほど先に消えるので、出るときと同じように下の色が尾を引く。line は最後の先端（ここを過ぎると何も残らない）
	struct {
		bool on = false;	  // 先端がもう入ってきた（まだなら、いつもと同じ絵）
		ExitPlan plan;
		double lead = 0.0, soft = 0.0, last_delay = 0.0;  // 先端の前の幅、後ろの幅、最後に消える塗りの遅れ
		int last = -1;							  // 最後に消える塗り
		std::vector<double> fill[ui::kMaxFills], line;
		std::vector<double> from, full;	 // かたまりごと：先端の t の始まりと終わり
	} leave;
	if (started && s.exit.kind == ui::kExitFollow && clock.clip_sec > 0.0) {
		double wait[ui::kMaxFills] = {}, late = 0.0;
		for (int k = 0; k < s.fill_count; k++)
			if (s.fills[k].on && s.fills[k].end <= 0.0) late = std::max(late, s.fills[k].start / 100.0 * s.fills[k].duration);
		for (int k = 0; k < s.fill_count; k++) {
			wait[k] = std::max(late - s.fills[k].start / 100.0 * s.fills[k].duration, 0.0);
			if (!s.fills[k].on || (leave.last >= 0 && wait[k] <= leave.last_delay)) continue;
			leave.last_delay = wait[k];
			leave.last = k;
		}
		const double spread = char_rank_last(obj->num, static_cast<CharOrder>(s.char_order)) * s.char_delay + last_rank * s.part_delay + leave.last_delay;
		// 粒は、先端が通り終わってから消えるまで待つ。ただし寿命が長いときは、クリップの4割まで（残りは早く消える。grain_age）
		const double tail = s.grain.amount > 0.0 && s.output == ui::kOutputResult ? std::min(s.grain.life, clock.clip_sec * 0.4) : 0.0;
		leave.plan = plan_exit(clock.clip_sec, s.exit.length, spread, tail);
		const double edge = std::max(s.edge_blur * 0.5, 0.5) + shift_px, shard = s.shard.size > 0.0 ? s.shard.width : 0.0;
		// 先端の前で見た目が変わる幅。光とゆがみは、先端が進んだ分だけ伸ばすので、ここには入れない
		leave.lead = edge + std::max({ s.line_width, s.gloss.amount > 0.0 ? s.gloss.round : 0.0,
									   s.water.amount > 0.0 ? s.water.pool * 2.5 : 0.0 });
		leave.soft = edge + s.tip.width + shard;
		double grown = 0.0;	 // 塗りの拡大で、先端より先に塗られる分
		for (int k = 0; k < s.fill_count; k++) {
			if (!s.fills[k].on) continue;
			grown = std::max(grown, s.fills[k].grow);
			if (!s.fills[k].keep_shape) leave.soft = std::max(leave.soft, edge + s.tip.width + shard + s.fills[k].grow);
		}
		const ProgressTimeline& ease = exit_timeline(d, s);
		// 先端は、見えている所だけを通る（始点の遅延で T が大きい所から始まるときや、最後まで塗り終わらないときに、
		// 何も変わらない時間や、急に消える所ができないように）
		for (const PartNow& n : clocks) {
			double reach = 1e30;
			if (s.drive == ui::kDriveProgress && !clock.per_full) reach = n.now.t;	// 進行度が動かない
			else if (!s.reverse && s.loop == ui::kLoopNone) {
				const double begin = leave.plan.end - (spread + leave.plan.length) * leave.plan.squeeze - clock.frame_sec, end = clock.clip_sec - clock.frame_sec;
				reach = std::max(clock.t_at(n.now.sec + begin, n.full), clock.t_at(n.now.sec + end, n.full));
			}
			double from = 0.0, full = 0.0;
			n.visible.front.span(leave.lead, leave.soft, reach, grown, from, full);
			leave.from.push_back(from);
			leave.full.push_back(std::max(full, from + 1e-3));
		}
		auto front = [&](size_t p, double delay) {
			const double t = exit_front(ease, leave.plan.progress(clock.frame_sec, delay_sec + ranks[p] * s.part_delay + delay), leave.from[p], leave.full[p]);
			leave.on = leave.on || t > kNoExit;
			return t;
		};
		for (size_t p = 0; p < clocks.size(); p++) {
			leave.line.push_back(front(p, leave.last_delay));
			// かけらは、最後の先端が来てから動き、離れ終わったら消える
			for (int k = 0; k < s.fill_count; k++) leave.fill[k].push_back(front(p, wait[k]) - (wait[k] >= leave.last_delay ? shard : 0.0));
		}
	}
	// 先端が形の中にある（まだ消え終わっていないかたまりがある）
	const bool leaving = leave.on && std::any_of(leave.line.begin(), leave.line.end(), [](double t) { return t < 1e29; });

	// 描く塗りを決める。見えない塗り（始まっていない、上の塗りに全部隠れる）は描かない（src/core/fill_plan.h）
	// 順序の小さい方から（同じなら塗りの番号順）
	// t が0以下（1フレーム目、進行度0%、オブジェクト毎の遅延で始まる前）は何も塗らない。
	// 始点の半径の中は T = 0 なので、そのままだと1フレーム目に点が出てしまう
	std::vector<std::vector<Band>> bands[ui::kMaxFills];  // [塗り][かたまり]
	FillPlan plan;
	if (started) {
		std::vector<int> order;
		for (int k = 0; k < s.fill_count; k++)
			if (s.fills[k].on) order.push_back(k);
		std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return s.fills[a].order < s.fills[b].order; });
		std::vector<PlanFill> fills;
		for (int k : order) {
			const auto& f = s.fills[k];
			PlanFill p;
			p.index = k;
			p.blend = static_cast<Blend>(f.blend);
			p.opacity = static_cast<float>(f.opacity);
			p.original = f.mode == ui::kFillOriginal;
			// 絵の切りかえでは、次の絵の無い所が透明になる
			p.opaque = (p.original && !next.on) || (f.mode == ui::kFillColor && f.color.a == 255) ||
					   (f.mode == ui::kFillGradient &&
						std::all_of(f.gradient.begin(), f.gradient.end(), [](const GradientStop& g) { return g.a >= 1.0f; }));
			// 先端から1になるまでの px。網点の先端では、縁のぼかしは使わない（render_ps.hlsl の band_cover）
			const double soft = (s.tip.width > 0.0f ? s.tip.width : std::max(s.edge_blur * 0.5, 0.5)) + shift_px;
			p.full = true;
			for (size_t i = 0; i < clocks.size(); i++) {
				const PartNow& n = clocks[i];
				// 帯を作るときの「秒 → t」。今の秒ちょうどは今の t（進行度100%で全部埋めるため）
				auto t_of_sec = [&](double sec) { return sec >= n.now.sec - 1e-9 ? n.now.t : clock.t_at(sec, n.full); };
				bands[k].push_back(make_bands(n.now.sec, f.start, f.end, f.repeat, f.duration, t_of_sec));
				const auto& b = bands[k].back();
				const double out = leave.on ? leave.fill[k][i] : kNoExit;
				// 絵の切りかえで元の絵を消す塗りは、消えたあとも「次の絵に変わった所」を描く
				const bool gone = out > 1e29 && !(p.original && next.on && s.switch_base == ui::kSwitchErase);
				p.started = p.started || (!gone && std::any_of(b.begin(), b.end(), [](const Band& x) { return x.t_start > -1e29f; }));
				p.full = p.full && bands_full(b, n.visible, soft) && !(out > -1e29);
			}
			p.grow = f.grow;
			p.blur = f.blur;
			p.displace = f.displace;
			p.keep_shape = f.keep_shape;
			fills.push_back(p);
		}
		plan = plan_fills(fills, c.visible.all_reached);
	}
	// 先端の縁取り（S10）：先端がまだ形の中にあるときだけ
	const bool draw_line = started && s.line_width > 0.0 && s.line_opacity > 0.0 &&
						   (leaving || !passed(s.line_width + std::max(s.edge_blur * 0.5, 0.5) + shift_px));
	// 塗りを重ねた後の見た目（S12）：水彩とつやは塗りがある間ずっと、ゆがみは先端が落ち着くまで
	const bool use_look = !plan.draw.empty() && (s.water.amount > 0.0 || s.gloss.amount > 0.0);
	const bool use_warp = started && s.warp.amount > 0.0 && (leaving || !passed(s.warp.width));
	// 先端の光（S13）：光らせる先端を [行][かたまり] に並べる。まだ無い先端と、尾まで通り過ぎた先端は除く
	std::vector<std::vector<Band>> fronts;
	size_t front_in = 0;  // ここまでが出るときの先端。後ろは退場の先端（S16）
	if (started && result_view && s.light.amount > 0.0 && s.output == ui::kOutputResult) {
		auto add_front = [&](auto&& t_of) {
			std::vector<Band> row;
			bool alive = false;
			for (size_t p = 0; p < clocks.size(); p++) {
				const Band b{ t_of(p), -1e30f };
				alive = alive || (b.t_start > -1e29f && !bands_full({ b }, clocks[p].visible, s.light.reach() + shift_px));
				row.push_back(b);
			}
			if (alive && static_cast<int>(fronts.size()) < kMaxBands) fronts.push_back(std::move(row));
		};
		if (s.light.front == ui::kFrontNow) {
			add_front([&](size_t p) { return clocks[p].now.t > 0.0 ? static_cast<float>(clocks[p].now.t) : -1e30f; });
		} else {
			for (int k = 0; k < s.fill_count; k++) {
				if (s.light.front != ui::kFrontAll && s.light.front != ui::kFrontFill1 + k) continue;
				if (bands[k].empty()) continue;	 // オフの塗り
				for (size_t b = 0; b < bands[k][0].size(); b++) add_front([&](size_t p) { return bands[k][p][b].t_start; });
			}
		}
	}
	if (leave.on && !leaving) fronts.clear();	// もう全部消えた
	front_in = fronts.size();
	if (started && result_view && leaving && s.light.amount > 0.0 && s.output == ui::kOutputResult) {
		// 帯の t_end には、先端の始まりの t を入れる（光の芯と尾を、先端が進んだ分だけ伸ばす。急に光らないように）
		auto add_exit = [&](const std::vector<double>& t) {
			if (t.empty() || static_cast<int>(fronts.size()) >= kMaxBands) return;
			fronts.emplace_back();
			for (size_t p = 0; p < t.size(); p++) fronts.back().push_back(Band{ static_cast<float>(t[p]), static_cast<float>(leave.from[p]) });
		};
		if (s.light.front == ui::kFrontNow) add_exit(leave.line);
		for (int k = 0; k < s.fill_count; k++)
			if (s.fills[k].on && (s.light.front == ui::kFrontAll || s.light.front == ui::kFrontFill1 + k)) add_exit(leave.fill[k]);
	}
	const bool draw_light = !fronts.empty();
	// 手描きのすき間（S15）：塗りがある間ずっと。後で埋めるときは、埋まり終わるまで
	const bool use_ink = started && s.stroke.on && !(s.stroke.settle && passed(ink_px));
	// かけら（S15）：全部落ち着くまで
	ShardFrame shards;
	bool use_shards = started && result_view && !c.shards.shards.empty();
	if (use_shards) {
		std::vector<double> t_now;
		for (const PartNow& n : clocks) t_now.push_back(n.now.t);
		pose_shards(c.shards, t_now, leave.on ? leave.line : std::vector<double>(), s.shard_pose, shards);
		use_shards = !shards.settled;
	}
	// 粒（S15）：今飛んでいる物
	GrainFrame grains;
	if (started && result_view && s.grain.amount > 0.0 && s.output == ui::kOutputResult) {
		std::vector<GrainLive> live;
		// 退場の粒の色：最後に消える塗りの色（出た所の塗りは、もう消えている）。元画像・レイヤーの塗りは、元画像から取る
		const FillSetting* last_fill = leave.on && leave.last >= 0 ? &s.fills[leave.last] : nullptr;
		std::vector<float> last_gradient;
		if (last_fill && last_fill->mode == ui::kFillGradient) build_gradient_lut(last_fill->gradient, 256, last_gradient, static_cast<ColorSpace>(last_fill->space));
		// 出てから age 秒の粒の年齢。退場（S16）では、クリップの終わりまでに寿命が来るように、早く年を取らせる
		const double rest = clock.clip_sec - clock.frame_sec;
		const bool hurry = s.exit.kind == ui::kExitFollow && clock.clip_sec > 0.0;
		auto grain_age = [&](double age) { return hurry && age + rest < s.grain.life ? age * s.grain.life / std::max(age + rest, 1e-9) : age; };
		auto site = c.grains.begin();
		for (size_t p = 0; p < clocks.size(); p++) {
			const Now& n = clocks[p].now;
			const auto end = part_on ? std::find_if(site, c.grains.end(), [&](const GrainSite& g) { return g.part != static_cast<int>(p); }) : c.grains.end();
			// もう消えた物は調べない（T の順に並んでいる）
			const double old = n.sec - s.grain.life, t_old = old > 0.0 ? clock.t_at(old, clocks[p].full) : -1.0;
			const auto from = std::lower_bound(site, end, t_old, [](const GrainSite& g, double t) { return g.t < t; });
			for (auto it = from; it != end && it->t < n.t; ++it) {
				const double age = n.sec - clock.sec_at(it->t, clocks[p].full);
				if (age >= 0.0 && age < s.grain.life) live.push_back(GrainLive{ static_cast<int>(it - c.grains.begin()), grain_age(age) });
			}
			if (leave.on) {
				const double delay = delay_sec + ranks[p] * s.part_delay + leave.last_delay;
				const double before = exit_front(exit_timeline(d, s), leave.plan.progress(clock.frame_sec - s.grain.life, delay), leave.from[p], leave.full[p]);
				const auto first = std::lower_bound(site, end, before, [](const GrainSite& g, double t) { return g.t < t; });
				for (auto it = first; it != end && it->t < leave.line[p]; ++it) {
					if (it->t >= n.t) break;	 // まだ出ていない所
					GrainLive g{ static_cast<int>(it - c.grains.begin()), 0.0 };
					g.age = clock.frame_sec - leave.plan.sec_at(exit_reaching(exit_timeline(d, s), it->t, leave.from[p], leave.full[p]), delay);
					if (g.age < 0.0 || g.age >= s.grain.life) continue;
					if (last_fill && last_fill->mode == ui::kFillColor) {
						g.own = true;
						g.rgb[0] = last_fill->color.r / 255.0f;
						g.rgb[1] = last_fill->color.g / 255.0f;
						g.rgb[2] = last_fill->color.b / 255.0f;
					} else if (!last_gradient.empty()) {
						// 繰り返しの帯は、いちばん新しい帯の色（S17）
						const double at = n.sec - g.age, sec_t = clock.sec_at(it->t, clocks[p].full), d_sec = last_fill->duration;
						const double wave = std::clamp(std::floor((at - sec_t) / d_sec - last_fill->start / 100.0), 0.0, last_fill->repeat - 1.0);
						const double tip = wave > 0.0 ? std::min(clock.t_at(at - wave * d_sec, clocks[p].full), static_cast<double>(clocks[p].visible.t_max)) : clocks[p].visible.t_max;
						const float u = gradient_u(static_cast<Mapping>(last_fill->mapping), static_cast<float>(at - (last_fill->mapping == ui::kMapTrail ? wave * d_sec : 0.0)), static_cast<float>(sec_t),
												   static_cast<float>(tip), it->t, clocks[p].visible.t_min, static_cast<float>(last_fill->duration));
						const float* rgb = &last_gradient[static_cast<size_t>(std::lround(u * 255.0f)) * 4];
						g.own = true;
						std::copy(rgb, rgb + 3, g.rgb);
					}
					g.age = grain_age(g.age);
					live.push_back(g);
				}
			}
			site = end;
		}
		if (!live.empty()) pose_grains(c.grains, live, s.grain, w, h, grains);
	}
	const bool draw_grains = grains.count > 0;
	// 元画像の塗りが全部を覆っていて、ほかに足す物が無ければ、元画像のまま（GPU で何もしない）
	if (result_view && plan.source_only && !draw_line && !draw_light && !use_look && !use_warp && !use_ink && !use_shards && !draw_grains && !next.on && s.output == ui::kOutputResult &&
		s.composite == ui::kCompositeNone && !s.preview_input) {
		timer.end(kStagePlan);
		record.as_is = true;
		g_frame_stats.add(record);
		return true;
	}

	// 塗られた秒の表と、塗り1〜5のグラデーション。使う塗りがあるときだけ作って送る
	constexpr int kTableN = 1024, kGradN = 256, kTableRows = 1 + ui::kMaxFills;
	SecTable sec_table;
	std::vector<uint16_t> table_data;
	for (int k : plan.draw) {
		if (!result_view || s.fills[k].mode != ui::kFillGradient) continue;
		if (table_data.empty()) table_data.resize(static_cast<size_t>(kTableN) * kTableRows * 4, 0);
		if (s.fills[k].mapping != ui::kMapFit && sec_table.sec.empty()) {
			build_sec_table([&](double t) { return clock.sec_at(t, t_full); }, c.packed.scale, kTableN, sec_table);
			for (int i = 0; i < kTableN; i++) {
				uint16_t* p = &table_data[static_cast<size_t>(i) * 4];
				split_half(sec_table.sec[static_cast<size_t>(i)] / sec_table.sec_scale, p[0], p[1]);
				p[3] = float_to_half(1.0f);
			}
		}
		std::vector<float> grad;
		build_gradient_lut(s.fills[k].gradient, kGradN, grad, static_cast<ColorSpace>(s.fills[k].space));
		for (int i = 0; i < kTableN; i++) {
			uint16_t* q = &table_data[(static_cast<size_t>(kTableN) * (1 + k) + i) * 4];
			const float* g = &grad[static_cast<size_t>(std::min(i, kGradN - 1)) * 4];
			for (int j = 0; j < 4; j++) q[j] = float_to_half(g[j]);
		}
	}

	// かたまりごとの表（S12。src/core/parts.h）：今の秒と t、描く塗りの帯、縁取りの帯
	std::vector<uint16_t> part_table;
	int part_rows = 0, part_row[ui::kMaxFills] = {}, stay_row[ui::kMaxFills] = {}, line_row = 0, front_row = 0;
	double part_sec_scale = 1.0;
	if (part_on) {
		std::vector<PartClock> heads;
		for (const PartNow& n : clocks) {
			PartClock pc;
			pc.sec = n.now.sec;
			pc.t = n.now.t;
			pc.t_min = n.visible.t_min;
			pc.t_max = n.visible.t_max;
			// 秒の表は画像全体の100%で作ってあるので、かたまりの100%に合わせて T を伸ばす
			pc.sec_k = clock.per_full ? t_full / n.full : 1.0;
			if (leave.on) {
				pc.t_out = leave.line[heads.size()] - (s.shard.size > 0.0 ? s.shard.width : 0.0);
				pc.t_run = std::max(leave.line[heads.size()] - leave.from[heads.size()], 0.0);
				pc.t_last = leave.full[heads.size()];
			}
			heads.push_back(pc);
			part_sec_scale = std::max(part_sec_scale, std::abs(n.now.sec));
		}
		std::vector<std::vector<Band>> rows;
		// 退場の先端の行（t が空なら、退場なし）
		auto add_out = [&](const std::vector<double>& t) {
			rows.emplace_back();
			for (size_t p = 0; p < clocks.size(); p++) rows.back().push_back(Band{ t.empty() ? kNoExit : static_cast<float>(t[p]), -1e30f });
		};
		auto add_bands = [&](int k) {
			const int first = kPartHeadRows + static_cast<int>(rows.size());
			const size_t count = bands[k][0].size();
			for (size_t b = 0; b < count; b++) {
				rows.emplace_back();
				for (const auto& part_bands : bands[k]) rows.back().push_back(part_bands[b]);
			}
			return first;
		};
		for (int k : plan.draw) {
			part_row[k] = add_bands(k);
			add_out(leave.fill[k]);
			if (!leave.on || !next.on) continue;
			stay_row[k] = add_bands(k);	 // 絵の切りかえで、元の絵を消す所（退場しない）
			add_out({});
		}
		line_row = kPartHeadRows + static_cast<int>(rows.size());
		if (draw_line) {
			rows.emplace_back();
			for (const PartNow& n : clocks) rows.back().push_back(Band{ n.now.t > 0.0 ? static_cast<float>(n.now.t) : -1e30f, -1e30f });
			add_out(leave.line);
		}
		front_row = kPartHeadRows + static_cast<int>(rows.size());
		rows.insert(rows.end(), fronts.begin(), fronts.end());
		build_part_table(heads, rows, c.packed.scale, part_sec_scale, part_table);
		part_rows = kPartHeadRows + static_cast<int>(rows.size());
	}

	// 4. GPU：塗りごとに描く → ぼかし → 合成。最後に下地の上に置く
	const LPCWSTR kSrc = L"resource:af2_src";
	const LPCWSTR kArrival = L"resource:af2_arrival";
	const LPCWSTR kTable = L"resource:af2_table";
	const LPCWSTR kGeom = L"resource:af2_geom";
	const LPCWSTR kParts = L"resource:af2_parts";
	const LPCWSTR kSpeedMap = L"resource:af2_speed_map";
	const LPCWSTR kFillLayer = L"resource:af2_fill_layer";
	const LPCWSTR kFillPlaced = L"resource:af2_fill_placed";
	const LPCWSTR kExtra = L"resource:af2_extra";
	const LPCWSTR kBackdrop = L"resource:af2_backdrop";
	const LPCWSTR kNone = L"resource:af2_none";	 // 使わない所に渡す1×1の透明
	constexpr int kWorks = 8;
	const LPCWSTR kWork[kWorks] = { L"resource:af2_work0", L"resource:af2_work1", L"resource:af2_work2", L"resource:af2_work3",
									L"resource:af2_work4", L"resource:af2_work5", L"resource:af2_work6", L"resource:af2_work7" };
	auto copy_object = [&](LPCWSTR name) {
		if (!v->copy_image_resource(name, L"object")) return false;
		made.add(name);
		return true;
	};
	auto upload = [&](LPCWSTR name, const uint16_t* data, int width, int height) {
		if (!v->set_image_resource_data(name, data, width, height, width * 8, INPUT_PIXEL_FORMAT::HF64)) return false;
		made.add(name);
		return true;
	};
	if (!copy_object(kSrc)) {
		log::warn(L"描画：元画像のコピーに失敗");
		return false;
	}
	static const uint16_t kClear[4] = { 0, 0, 0, 0 };
	// 確認表示では中身を入れ替えて送る
	std::vector<uint16_t> swapped;
	const size_t n_px = static_cast<size_t>(w) * h;
	if (s.view == ui::kViewSpeedMap) {
		// B（F）を速度マップに（マップが無いときは1＝白）
		swapped = c.packed.data;
		const uint16_t one = float_to_half(1.0f);
		for (size_t i = 0; i < n_px; i++) swapped[i * 4 + 2] = c.field.map_half.empty() ? one : c.field.map_half[i];
	} else if (s.view == ui::kViewBorders && c.field.shape_half.size() == n_px) {
		// R = 形、G = 橋
		swapped = c.packed.data;
		for (size_t i = 0; i < n_px; i++) {
			swapped[i * 4 + 0] = c.field.shape_half[i];
			swapped[i * 4 + 1] = c.field.bridge_half[i];
		}
	}
	// 下地が速度マップのとき：A に速度マップを入れた画像を、仕上げにだけ渡す
	std::vector<uint16_t> speed_map;
	if (result_view && map_base) {
		speed_map.resize(n_px * 4);
		const uint16_t one = float_to_half(1.0f);
		for (size_t i = 0; i < n_px; i++) speed_map[i * 4 + 3] = c.field.map_half.empty() ? one : c.field.map_half[i];
	}
	// T と形は、同じ物なら GPU に置いた物を使う（gpu_cache.h）
	auto upload_cached = [&](LPCWSTR name, const std::vector<uint16_t>& data, gpu::CachedTexture& texture) {
		if (!gpu::send_cached(v, name, data, w, h, texture)) return false;
		made.add(name);
		return true;
	};
	// 何も塗らないとき（始まる前、オブジェクト毎の遅延で待っている物）は、T も形も読まない
	const bool need_arrival = cache && (!result_view || !plan.draw.empty() || draw_line || draw_light);
	const bool has_geom = need_arrival && c.geom_half.size() == n_px * 4;
	const LPCWSTR arrival_res = need_arrival ? kArrival : kNone;
	const LPCWSTR table_res = table_data.empty() ? kNone : kTable;
	const LPCWSTR geom_res = has_geom ? kGeom : kNone;
	const LPCWSTR parts_res = part_table.empty() ? kNone : kParts;
	const bool has_extra = (use_ink || use_shards) && c.extra.size() == n_px * 4;
	timer.end(kStagePlan);
	if (!upload(kNone, kClear, 1, 1) ||
		(need_arrival && !(swapped.empty() ? upload_cached(kArrival, c.packed.data, cache->packed_gpu) : upload(kArrival, swapped.data(), w, h))) ||
		(!table_data.empty() && !upload(kTable, table_data.data(), kTableN, kTableRows)) ||
		(!part_table.empty() && !upload(kParts, part_table.data(), static_cast<int>(clocks.size()), part_rows)) ||
		(!speed_map.empty() && !upload(kSpeedMap, speed_map.data(), w, h)) ||
		(has_geom && !upload_cached(kGeom, c.geom_half, cache->geom_gpu)) || (has_extra && !upload_cached(kExtra, c.extra, cache->extra_gpu))) {
		log::warn(L"描画：T・表・形の送信に失敗");
		return false;
	}
	timer.end(kStageSend);

	// render_ps.hlsl の cbuffer と同じ並び（16バイトずつ）
	struct RenderParams {
		float t_now, t_scale, t_vis_max;
		int view;
		int antialias, fill_mode, mapping, band_count;
		float color[4];
		float now_sec, duration, sec_scale, t_min;
		float edge_blur;
		int table_n, grad_n, grad_row;
		float grow, displace, displace_size;
		uint32_t seed;
		int keep_shape;
		float wob_amp, wob_size, wob_time;
		uint32_t wob_seed;
		int tile, tip_pattern;
		float line_width;
		float tip_width, tip_size, tip_cos, tip_sin;
		int part_on, part_row;
		float part_sec, bleed;
		float bleed_size;
		uint32_t bleed_seed;
		int switch_on;
		float t_out;
		float bands[kMaxBands][4];
	};
	static_assert(sizeof(RenderParams) == 176 + kMaxBands * 16, "constant buffer size");
	auto set_bands = [](RenderParams& rp, const std::vector<Band>& list) {
		rp.band_count = static_cast<int>(list.size());
		for (size_t i = 0; i < list.size(); i++) {
			rp.bands[i][0] = list[i].t_start;
			rp.bands[i][1] = list[i].t_end;
		}
	};
	auto render_params = [&](int k, int view) {
		const auto& f = s.fills[k];
		RenderParams rp{};
		rp.t_now = static_cast<float>(now.t);
		rp.t_scale = c.packed.scale;
		rp.t_vis_max = c.visible.t_max;
		rp.view = view;
		rp.antialias = s.antialias ? 1 : 0;
		rp.fill_mode = f.mode;
		rp.mapping = f.mapping;
		// かたまりごとのときは、帯の数だけ使う（帯の値は表から読む）
		if (!bands[k].empty()) set_bands(rp, bands[k][0]);
		rp.color[0] = f.color.r / 255.0f;
		rp.color[1] = f.color.g / 255.0f;
		rp.color[2] = f.color.b / 255.0f;
		rp.color[3] = f.color.a / 255.0f;
		rp.now_sec = static_cast<float>(now.sec);
		rp.duration = static_cast<float>(f.duration);
		rp.sec_scale = sec_table.sec_scale;
		rp.t_min = c.visible.t_min;
		rp.edge_blur = static_cast<float>(s.edge_blur);
		rp.table_n = kTableN;
		rp.grad_n = kGradN;
		rp.grad_row = 1 + k;
		rp.grow = static_cast<float>(f.grow);
		rp.displace = static_cast<float>(f.displace);
		rp.displace_size = static_cast<float>(f.displace_size);
		rp.seed = f.seed;
		rp.keep_shape = f.keep_shape ? 1 : 0;
		rp.wob_amp = static_cast<float>(s.wobble_amount);
		rp.wob_size = static_cast<float>(s.wobble_size);
		rp.wob_time = static_cast<float>(now.sec * s.wobble_speed);
		rp.wob_seed = s.wobble_seed;
		rp.tile = f.tile ? 1 : 0;
		rp.tip_pattern = static_cast<int>(s.tip.pattern);
		rp.tip_width = s.tip.width;
		rp.tip_size = s.tip.size;
		rp.tip_cos = std::cos(s.tip.angle_deg * 3.14159265f / 180.0f);
		rp.tip_sin = std::sin(s.tip.angle_deg * 3.14159265f / 180.0f);
		rp.part_on = part_on ? 1 : 0;
		rp.part_row = part_row[k];
		rp.part_sec = static_cast<float>(part_sec_scale);
		rp.bleed = static_cast<float>(s.water.bleed);
		rp.bleed_size = static_cast<float>(s.water.size);
		rp.bleed_seed = s.water.seed;
		rp.switch_on = (next.on ? 1 : 0) | (part_on && s.part_split != ui::kSplitApart ? 2 : 0);
		rp.t_out = leave.on ? static_cast<float>(leave.fill[k][0]) : kNoExit;
		return rp;
	};
	// 塗り方「レイヤー」の画像（S9）。使わない塗りと読めないときは1×1の透明
	bool fill_layer_made = false, fill_placed_made = false;
	auto fill_layer_of = [&](int k) -> LPCWSTR {
		const auto& f = s.fills[k];
		if (f.mode != ui::kFillLayer || f.layer <= 0) return kNone;
		if (fill_layer_made) v->release_image_resource(kFillLayer);
		wchar_t name[32];
		std::swprintf(name, 32, L"layer:%d", f.layer - 1);	// 0始まり（docs/05 #12）
		fill_layer_made = v->copy_image_resource(kFillLayer, name);
		const int state = fill_layer_made ? 1 : 0;
		if (d->last_fill_layer[k] != f.layer || d->last_fill_layer_state[k] != state) {
			d->last_fill_layer[k] = f.layer;
			d->last_fill_layer_state[k] = state;
			if (fill_layer_made) log::info(L"塗り%dのレイヤー%d（\"%ls\"）を読んだ", k + 1, f.layer, name);
			else log::warn(L"塗り%dのレイヤー%d（\"%ls\"）を読めない", k + 1, f.layer, name);
		}
		if (!fill_layer_made) return kNone;
		// 画面の位置のまま使うときは、この画像の大きさに置き直す（S15）
		Placement place;
		int lw = 0, lh = 0;
		if (s.layer_place != ui::kPlaceScreen || !layer_placement(v, d, f.layer, place) || !v->get_image_resource_size(kFillLayer, &lw, &lh)) return kFillLayer;
		if (!fill_placed_made) create(kFillPlaced);
		fill_placed_made = true;
		return place_image(kFillLayer, lw, lh, place, f.tile, kFillPlaced) ? kFillPlaced : kNone;
	};
	auto render_fill = [&](RenderParams& rp, LPCWSTR layer, LPCWSTR target, const wchar_t* what) {
		LPCWSTR res[] = { kSrc, arrival_res, table_res, geom_res, layer, parts_res, next.on ? kNext : kNone };
		return run(g_render_ps, static_cast<int>(sizeof(g_render_ps)), target, res, 7, &rp, static_cast<int>(sizeof(rp)), what);
	};

	// 確認表示：塗り1の設定で1回だけ描く
	if (!result_view) {
		const int view = s.view == ui::kViewArrival ? 1 : s.view == ui::kViewSeeds ? 2 : s.view == ui::kViewSpeedMap ? 3 : 4;
		RenderParams rp = render_params(0, view);
		const bool shown = render_fill(rp, kNone, L"object", L"確認表示");
		if (shown) restore.from = nullptr;
		return shown;
	}

	// 作業用の画像。使うときに作る（1つ目の塗りだけなら1枚、重ねるときは3枚、ぼかすときは1枚足す）。
	// どれもシェーダーで全部の画素を書くので、最初の中身はいらない
	constexpr int kBlurWork = kWorks - 1;
	bool work_made[kWorks] = {};
	auto work = [&](int i) -> LPCWSTR {
		if (!work_made[i]) {
			create(kWork[i]);
			work_made[i] = true;
		}
		return kWork[i];
	};
	struct BlurParams {
		int dir[2];
		float sigma, stride;
		int taps, keep_shape, unused[2];
	};
	static_assert(sizeof(BlurParams) == 32, "constant buffer size");
	struct CompositeParams {
		int mode;
		float opacity;
		int first, unused;
	};
	static_assert(sizeof(CompositeParams) == 16, "constant buffer size");
	// 半径 = ぼかし（3σ）。大きいときは片側64個に間引く。image を横・縦の順にぼかす
	auto blur_image = [&](LPCWSTR image, double radius, bool keep_shape, const wchar_t* what) {
		BlurParams bp{};
		bp.sigma = static_cast<float>(radius / 3.0);
		bp.taps = std::clamp(static_cast<int>(std::ceil(radius)), 1, 64);
		bp.stride = static_cast<float>(radius / bp.taps);
		bp.keep_shape = keep_shape ? 1 : 0;
		LPCWSTR r0[] = { image, kSrc };
		bp.dir[0] = 1;
		bp.dir[1] = 0;
		if (!run(g_blur_ps, static_cast<int>(sizeof(g_blur_ps)), work(kBlurWork), r0, 2, &bp, static_cast<int>(sizeof(bp)), what)) return false;
		LPCWSTR r1[] = { work(kBlurWork), kSrc };
		bp.dir[0] = 0;
		bp.dir[1] = 1;
		return run(g_blur_ps, static_cast<int>(sizeof(g_blur_ps)), image, r1, 2, &bp, static_cast<int>(sizeof(bp)), what);
	};
	int acc = -1;  // 今までの重ねが入っている作業用の画像（−1 = まだ何も無い）
	// 形の外に出る塗り（形を保たない拡大・ぼかし・ディスプレイスと、縁取りの光）だけの重ね。
	// 縁のピクセルの、形の外の分に使う（final_ps.hlsl）。無ければ −1、全部が形の外に出るなら acc と同じ番号
	int spill = -1;
	int reveal = -1;  // 絵の切りかえ（S15）：次の絵に変わった割合。使わなければ −1
	auto free_work = [&](int other) {	 // acc・spill・reveal・other のどれでもない物（多くても5枚目で見つかる）
		for (int i = 0;; i++)
			if (i != acc && i != spill && i != reveal && i != other) return i;
	};
	// 作業用の画像 layer（−1 = 透明）を、重ね stack に足す
	auto add_to = [&](int& stack, int layer, int mode, double opacity, const wchar_t* what) {
		if (stack < 0 && opacity >= 1.0) {
			stack = layer;	 // 下が何も無く、不透明度100%なら、合成の結果は同じ絵（plan が下の無いシルエット・ステンシルを外している）
			return true;
		}
		const int target = free_work(layer);
		CompositeParams cp{ mode, static_cast<float>(opacity), stack < 0 ? 1 : 0, 0 };
		LPCWSTR res[] = { stack < 0 ? kNone : kWork[stack], layer < 0 ? kNone : kWork[layer] };
		const bool done = run(g_composite_ps, static_cast<int>(sizeof(g_composite_ps)), work(target), res, 2, &cp, static_cast<int>(sizeof(cp)), what);
		stack = target;
		return done;
	};
	// layer を今までの重ねに足す。outside：形の外に出る物
	auto add_layer = [&](int layer, int mode, double opacity, bool outside, const wchar_t* what) {
		const bool same = outside && spill == acc;
		if (!add_to(acc, layer, mode, opacity, what)) return false;
		if (same) {
			spill = acc;
			return true;
		}
		// 形の外では、シルエット・ステンシルの下に何も無ければ何も残らない
		const bool erase = mode == ui::kBlendSilhouette || mode == ui::kBlendStencil;
		if (outside && !(erase && spill < 0)) return add_to(spill, layer, mode, opacity, what);
		// 形の中だけのステンシルは、形の外では全部を消す（acc に足したあとなので、layer の画像は使い回してよい）
		if (!outside && mode == ui::kBlendStencil && spill >= 0) return add_to(spill, -1, mode, opacity, what);
		return true;
	};
	bool ok = true;
	for (int k : plan.draw) {
		const auto& f = s.fills[k];
		const int layer = free_work(-1);
		RenderParams rp = render_params(k, 0);
		ok = render_fill(rp, fill_layer_of(k), work(layer), L"塗り") && (f.blur <= 0.0 || blur_image(kWork[layer], f.blur, f.keep_shape, L"ぼかし")) &&
			 add_layer(layer, f.blend, f.opacity, !f.keep_shape && (f.grow > 0.0 || f.blur > 0.0 || f.displace > 0.0), L"合成");
		if (ok && next.on && s.switch_base == ui::kSwitchErase && f.mode == ui::kFillOriginal) {
			// 次の絵に変わった所を、白で描いておく（次の絵が透明な所でも、元の絵を消すため）
			const int white = free_work(-1);
			rp.fill_mode = ui::kFillColor;
			for (float& x : rp.color) x = 1.0f;
			rp.t_out = kNoExit;
			if (leave.on) rp.part_row = stay_row[k];
			ok = render_fill(rp, kNone, work(white), L"絵の切りかえ") && (f.blur <= 0.0 || blur_image(kWork[white], f.blur, f.keep_shape, L"ぼかし")) &&
				 add_to(reveal, white, ui::kBlendNormal, f.opacity, L"絵の切りかえ");
		}
		if (!ok) break;
	}

	// surface.hlsli の cbuffer と同じ並び（S12。水彩・つや・ゆがみ）
	struct SurfaceParams {
		float t_now, t_scale;
		int part_on;
		float gloss;
		float wob_amp, wob_size, wob_time;
		uint32_t wob_seed;
		float bleed, bleed_size;
		uint32_t bleed_seed;
		float water;
		float pool, mottle, round_px, shine;
		float light[3], warp_amp;
		float warp_width, warp_size, warp_time;
		uint32_t warp_seed;
		float clear, refract;
		int bg_on;
		float t_out;
		float bg_matrix[4], bg_pos[2];
		float t_run, unused2;
	};
	static_assert(sizeof(SurfaceParams) == 144, "constant buffer size");
	SurfaceParams sp{};
	sp.t_out = leave.on ? static_cast<float>(leave.line[0] - (s.shard.size > 0.0 ? s.shard.width : 0.0)) : kNoExit;
	sp.t_run = leave.on ? static_cast<float>(std::max(leave.line[0] - leave.from[0], 0.0)) : 0.0f;
	if (use_look || use_warp) {
		sp.t_now = static_cast<float>(now.t);
		sp.t_scale = c.packed.scale;
		sp.part_on = part_on ? 1 : 0;
		sp.gloss = static_cast<float>(s.gloss.amount);
		sp.wob_amp = static_cast<float>(s.wobble_amount);
		sp.wob_size = static_cast<float>(s.wobble_size);
		sp.wob_time = static_cast<float>(now.sec * s.wobble_speed);
		sp.wob_seed = s.wobble_seed;
		sp.bleed = static_cast<float>(s.water.bleed);
		sp.bleed_size = static_cast<float>(s.water.size);
		sp.bleed_seed = s.water.seed;
		sp.water = static_cast<float>(s.water.amount);
		sp.pool = static_cast<float>(s.water.pool);
		sp.mottle = static_cast<float>(s.water.mottle);
		sp.round_px = static_cast<float>(s.gloss.round);
		sp.shine = static_cast<float>(s.gloss.shine);
		// 光は画面の「向き」の方から、斜め手前に当てる（0° = 右、90° = 下）
		const double rad = s.gloss.angle * 3.14159265358979323846 / 180.0;
		sp.light[0] = static_cast<float>(std::cos(rad) * 0.75);
		sp.light[1] = static_cast<float>(std::sin(rad) * 0.75);
		sp.light[2] = static_cast<float>(std::sqrt(1.0 - 0.75 * 0.75));
		sp.warp_amp = static_cast<float>(s.warp.amount);
		sp.warp_width = static_cast<float>(s.warp.width);
		sp.warp_size = static_cast<float>(s.warp.size);
		sp.warp_time = static_cast<float>(now.sec * s.warp.speed);
		sp.warp_seed = s.warp.seed;
		sp.clear = static_cast<float>(s.gloss.clear);
		sp.refract = static_cast<float>(s.gloss.refract);
	}
	auto run_surface = [&](const BYTE* code, int size, int target, LPCWSTR* res, int n, const wchar_t* what) {
		return run(code, size, work(target), res, n, &sp, static_cast<int>(sizeof(sp)), what);
	};
	if (ok && use_look && acc >= 0) {
		LPCWSTR slope = kNone;
		int slope_work = -1;
		if (s.gloss.amount > 0.0) {
			// 盛り上がりの傾き → ならす（丸みの尾根の筋を消す）
			slope_work = free_work(-1);
			LPCWSTR res[] = { arrival_res, geom_res, parts_res };
			ok = run_surface(g_slope_ps, static_cast<int>(sizeof(g_slope_ps)), slope_work, res, 3, L"つや") &&
				 blur_image(kWork[slope_work], 2.0 + s.gloss.round * 0.2, false, L"つや");
			slope = kWork[slope_work];
		}
		// 透明な液体の屈折：後ろの画面を写して、ずらして読む（S13）
		LPCWSTR back = kNone;
		if (s.gloss.amount > 0.0 && s.gloss.clear > 0.0 && s.gloss.refract != 0.0 && s.gloss.back == ui::kBackScreen) {
			Backdrop b;
			if (copy_backdrop(v, d, kBackdrop, b)) {
				made.add(kBackdrop);
				back = kBackdrop;
				sp.bg_on = 1;
				std::copy(b.matrix, b.matrix + 4, sp.bg_matrix);
				std::copy(b.pos, b.pos + 2, sp.bg_pos);
			}
		}
		auto look = [&](int& stack) {
			const int target = free_work(slope_work);
			LPCWSTR res[] = { kWork[stack], arrival_res, geom_res, slope, parts_res, back };
			ok = ok && run_surface(g_look_ps, static_cast<int>(sizeof(g_look_ps)), target, res, 6, L"水彩・液体");
			if (ok) stack = target;
		};
		const bool same = spill == acc;
		if (spill >= 0 && !same) look(spill);
		look(acc);
		if (same) spill = acc;
	}
	if (ok && draw_line) {
		// 今の先端に幅 px の線（単色、帯は今の t だけ）。形の外には出さない。光はぼかして加算で重ねる
		RenderParams rp = render_params(0, 0);
		rp.fill_mode = ui::kFillColor;
		rp.color[0] = s.line_color.r / 255.0f;
		rp.color[1] = s.line_color.g / 255.0f;
		rp.color[2] = s.line_color.b / 255.0f;
		rp.color[3] = s.line_color.a / 255.0f;
		set_bands(rp, { Band{ static_cast<float>(now.t), -1e30f } });
		rp.part_row = line_row;
		rp.t_out = leave.on ? static_cast<float>(leave.line[0]) : kNoExit;
		rp.grow = 0.0f;
		rp.displace = 0.0f;
		rp.keep_shape = 1;
		rp.tip_width = 0.0f;
		rp.line_width = static_cast<float>(s.line_width);
		const int layer = free_work(-1);
		ok = render_fill(rp, kNone, work(layer), L"縁取り") && add_layer(layer, ui::kBlendNormal, s.line_opacity, false, L"縁取り");
		if (ok && s.line_glow > 0.0) {
			// 線の絵が今の重ねそのもの（塗りが無い）なら、ぼかすと線まで消えるので描き直す
			const int glow = acc == layer ? free_work(-1) : layer;
			if (glow != layer) ok = render_fill(rp, kNone, work(glow), L"縁取り");
			ok = ok && blur_image(kWork[glow], s.line_glow, false, L"縁取りの光") && add_layer(glow, ui::kBlendAdd, s.line_opacity, true, L"縁取りの光");
		}
	}
	if (fill_layer_made) v->release_image_resource(kFillLayer);
	struct FinalParams {
		int composite, has_fill, preview, has_spill;
		int output, ready, before_mode, has_reveal;
	};
	static_assert(sizeof(FinalParams) == 32, "constant buffer size");
	auto run_final = [&](LPCWSTR target, FinalParams fp) {
		LPCWSTR res[] = { acc < 0 ? kNone : kWork[acc], kSrc, speed_map.empty() ? kNone : kSpeedMap, spill < 0 ? kNone : kWork[spill],	// 塗りが無ければ t0 は読まない
						  next.on ? kBefore : kNone, reveal < 0 ? kNone : kWork[reveal] };
		return run(g_final_ps, static_cast<int>(sizeof(g_final_ps)), target, res, 6, &fp, static_cast<int>(sizeof(fp)), L"仕上げ");
	};
	// 手描き（S15）：線が通らないすき間を抜く。target に描く
	auto run_ink = [&](LPCWSTR image, LPCWSTR target) {
		struct {
			float t_now, t_scale;
			int part_on;
			float settle, wob[3];
			uint32_t wob_seed;
			float bleed[2];
			uint32_t bleed_seed;
			int unused;
		} ip{};
		static_assert(sizeof(ip) == 48, "constant buffer size");
		ip.t_now = static_cast<float>(now.t);
		ip.t_scale = c.packed.scale;
		ip.part_on = part_on ? 1 : 0;
		ip.settle = static_cast<float>(ink_px);
		LPCWSTR res[] = { image, arrival_res, kExtra, parts_res };
		return run(g_ink_ps, static_cast<int>(sizeof(g_ink_ps)), target, res, 4, &ip, static_cast<int>(sizeof(ip)), L"手描き");
	};
	// かけら（S15）：動いているかけらを、回しながら・ずらしながら描く
	const LPCWSTR kCells = L"resource:af2_shard_cells", kMoving = L"resource:af2_shard_move", kShardTiles = L"resource:af2_shard_tiles",
				  kShardList = L"resource:af2_shard_list";
	const bool shard_pass = ok && use_shards && has_extra &&
							upload(kCells, shards.cells.data(), kTableWidth, shards.cell_rows) && upload(kMoving, shards.move.data(), kTableWidth, shards.move_rows) &&
							upload(kShardTiles, shards.tiles.tiles.data(), shards.tiles.width, shards.tiles.height) &&
							upload(kShardList, shards.tiles.list.data(), kTableWidth, shards.tiles.list_rows);
	auto run_shards = [&](LPCWSTR image, LPCWSTR target, bool glow) {
		const bool warped = use_warp && has_geom;
		int params[4] = { glow ? 1 : 0, warped ? 1 : 0, 0, 0 };
		LPCWSTR res[] = { image, kExtra, kCells, kMoving, kShardTiles, kShardList, warped ? geom_res : kNone };
		return run(g_shard_ps, static_cast<int>(sizeof(g_shard_ps)), target, res, 7, params, static_cast<int>(sizeof(params)), L"かけら");
	};
	auto run_warp = [&](LPCWSTR image, LPCWSTR target) {
		LPCWSTR res[] = { image, arrival_res, geom_res, parts_res };
		return run(g_warp_ps, static_cast<int>(sizeof(g_warp_ps)), target, res, 4, &sp, static_cast<int>(sizeof(sp)), L"ゆがみ");
	};
	// 作業用の画像 stack を、pass を通した物に置き換える
	auto pass_through = [&](int& stack, auto&& pass) {
		if (!ok || stack < 0) return;
		const int target = free_work(-1);
		ok = pass(kWork[stack], work(target));
		if (ok) stack = target;
	};
	const bool ink_pass = use_ink && has_extra;
	if (ink_pass) {
		pass_through(acc, run_ink);
		pass_through(reveal, run_ink);
	}
	const bool warp_pass = use_warp && has_geom;
	bool ready = false;
	if (ok && (warp_pass || shard_pass) && acc >= 0) {
		// 先端のゆがみ・かけら：縁のアルファまで掛けた絵を作ってから、ずらして読む
		const int whole = free_work(-1);
		ok = run_final(work(whole), FinalParams{ ui::kCompositeNone, 1, 0, spill >= 0 ? 1 : 0, ui::kOutputResult, 0, 0, 0 });
		if (ok) {
			acc = whole;
			spill = -1;
		}
		auto shard = [&](LPCWSTR image, LPCWSTR target) { return run_shards(image, target, false); };
		for (int* stack : { &acc, &reveal }) {
			if (stack == &reveal && leave.on) continue;	 // 退場では、消えた元の絵を出さない
			if (warp_pass) pass_through(*stack, run_warp);
			if (shard_pass) pass_through(*stack, shard);
		}
		ready = ok;
	}
	const FinalParams last{ s.composite, ok && acc >= 0 ? 1 : 0, s.preview_input ? 1 : 0, spill >= 0 ? 1 : 0, s.output, ready ? 1 : 0,
							!next.on ? 0 : s.switch_base == ui::kSwitchErase ? 1 : 2, reveal >= 0 ? 1 : 0 };
	// 最後に粒を描くときは、その前の絵を作業用の画像に置く
	const LPCWSTR kFinished = L"resource:af2_finished";
	if (draw_grains) create(kFinished);
	const LPCWSTR finished = draw_grains ? kFinished : L"object";
	bool ok2 = false;
	if (ok && draw_light) {
		// 先端の光（S13）は、仕上げた絵の上に足す（縁のアルファを掛けると、形の縁で光が切れて見えるため）
		LightParams lp{};
		lp.t_now = static_cast<float>(now.t);
		lp.t_scale = c.packed.scale;
		lp.part_on = part_on ? 1 : 0;
		lp.front_count = static_cast<int>(fronts.size());
		lp.wob_amp = static_cast<float>(s.wobble_amount);
		lp.wob_size = static_cast<float>(s.wobble_size);
		lp.wob_time = static_cast<float>(now.sec * s.wobble_speed);
		lp.wob_seed = s.wobble_seed;
		lp.bleed = static_cast<float>(s.water.bleed);
		lp.bleed_size = static_cast<float>(s.water.size);
		lp.bleed_seed = s.water.seed;
		lp.tint_mode = s.light.tint == ui::kTintFill && acc >= 0 ? 1 : 0;
		lp.tint[0] = s.light.color.r / 255.0f;
		lp.tint[1] = s.light.color.g / 255.0f;
		lp.tint[2] = s.light.color.b / 255.0f;
		lp.core_px = static_cast<float>(s.light.width);
		lp.tail_px = static_cast<float>(s.light.tail);
		lp.spark = static_cast<float>(s.light.spark);
		lp.spark_size = static_cast<float>(s.light.spark_size);
		lp.spark_time = static_cast<float>(now.sec * s.light.spark_speed);
		lp.spark_seed = s.light.seed;
		lp.front_row = front_row;
		for (size_t k = 0; k < fronts.size(); k++) {
			lp.fronts[k][0] = fronts[k][0].t_start;
			lp.fronts[k][1] = k < front_in ? 0.0f : 1.0f;
			lp.fronts[k][2] = fronts[k][0].t_end;
			lp.fronts[k][3] = leave.on ? static_cast<float>(leave.full[0]) : 0.0f;
		}
		const LPCWSTR kLight = L"resource:af2_light", kSpare = L"resource:af2_light_spare";
		create(kLight);
		LPCWSTR lres[] = { lp.tint_mode ? kWork[acc] : kNone, kSrc, arrival_res, parts_res };
		ok = run(g_light_ps, static_cast<int>(sizeof(g_light_ps)), kLight, lres, 4, &lp, static_cast<int>(sizeof(lp)), L"先端の光");
		LPCWSTR light = kLight;
		// 絵と同じように、光も抜く・ゆがませる・動かす
		bool spare_made = false;
		auto light_through = [&](auto&& pass) {
			if (!ok) return;
			if (!spare_made) create(kSpare);
			spare_made = true;
			LPCWSTR target = light == kLight ? kSpare : kLight;
			ok = pass(light, target);
			light = target;
		};
		if (ink_pass) light_through(run_ink);
		if (ready && warp_pass) light_through(run_warp);
		if (ready && shard_pass) light_through([&](LPCWSTR image, LPCWSTR target) { return run_shards(image, target, true); });
		const int whole = free_work(-1);
		ok = ok && run_final(work(whole), last) && add_light(v, s, made.names, run, kWork[whole], light, kSrc, kNone, finished, w, h);
		if (ok) ok2 = true;
	}
	if (!ok2) ok2 = run_final(finished, last);
	if (draw_grains && ok2) {
		const LPCWSTR kGrains = L"resource:af2_grains", kGrainTiles = L"resource:af2_grain_tiles", kGrainList = L"resource:af2_grain_list";
		int params[4] = { static_cast<int>(s.grain.kind), acc >= 0 ? 1 : 0, 0, 0 };
		LPCWSTR res[] = { kFinished, acc >= 0 ? kWork[acc] : kNone, kSrc, kGrains, kGrainTiles, kGrainList };
		ok2 = upload(kGrains, grains.data.data(), kTableWidth, grains.rows) && upload(kGrainTiles, grains.tiles.tiles.data(), grains.tiles.width, grains.tiles.height) &&
			  upload(kGrainList, grains.tiles.list.data(), kTableWidth, grains.tiles.list_rows) &&
			  run(g_grain_ps, static_cast<int>(sizeof(g_grain_ps)), L"object", res, 6, params, static_cast<int>(sizeof(params)), L"先端の粒");
		// 粒を描けないときも、塗りの絵は出す
		if (!ok2) ok2 = run_final(L"object", last);
	}
	if (ok2) restore.from = nullptr;
	timer.end(kStageDraw);
	record.drawn = static_cast<int>(plan.draw.size());
	record.waiting = waiting;
	g_frame_stats.add(record);
	return ok && ok2;
}

} // namespace af2::engine
