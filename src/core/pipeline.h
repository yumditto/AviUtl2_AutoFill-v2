// 入力のアルファから T と確認表示用の画像を作る（CPU の処理をまとめた物。S8）
// engine.cpp と af2cli の bench が同じ処理を通るように、ここに置く
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/bridge.h"
#include "core/color_parts.h"
#include "core/fill_plan.h"
#include "core/fmm.h"
#include "core/half.h"
#include "core/image.h"
#include "core/parts.h"
#include "core/resample.h"
#include "core/seed_trail.h"
#include "core/seeds.h"
#include "core/shards.h"
#include "core/speed_map.h"
#include "core/strokes.h"
#include "core/trail.h"

namespace af2 {

enum class SourceKind { Points = 0, Noise = 1, Layer = 2, Edge = 3, Brightness = 4 };

struct ArrivalInput {
	ImageF alpha;  // 0〜1。全体が 0.5 より薄い画像は、いちばん濃い所が1になるように割って渡す（形の見分けに 0.5 を使うので）
	double alpha_peak = 1.0;  // 割った数。速さは元のアルファ（alpha × alpha_peak）で決める
	ImageF luma;   // 輝度×アルファ（流れのマップを使うときだけ）
	double border = 0.0;		// 境界の強さ 0〜1
	double border_expand = 0.0; // px

	bool bridge_auto = false;
	double bridge_max_distance = 0.0;
	double bridge_thickness = 0.0;
	std::vector<Segment> bridge_lines;	// 画像の座標
	ImageF bridge_layer;				// 別レイヤーの値（中央に置く）。空なら無し

	bool map_border = false, map_flow = false, map_turbulence = false;
	BorderSlowParams border_slow;
	FlowParams flow;
	TurbulenceParams turbulence;
	ImageF map_layer;  // 空なら無し
	double map_influence = 0.0;

	SourceKind source = SourceKind::Points;
	std::vector<Source> points;	 // 画像の座標。半径0でも確認表示は1pxの円
	NoiseSeedParams noise;
	std::function<double(double)> sec_to_t;
	ImageF layer_value;	 // レイヤー始点。空なら始点無し
	// 明るさ始点（S9）：元画像の明るさや色（0〜1、出力の大きさ）
	ImageF source_value;
	double value_duration = 2.0, value_contrast = 100.0;
	bool value_invert = false;
	// 辺始点（S9）
	EdgeMode edge_mode = EdgeMode::Direction;
	double edge_angle = 0.0;

	// 線画の線（S9）：1 = 線（形の中で境界として扱い、塗りは線の両側が埋まってから線に入る）。空なら無し
	ImageF wall;
	// 速度マップの元画像の明るさ・色（S9。0〜1、出力の大きさ）。空なら無し
	ImageF map_image;
	// 輪郭を先に（S10）：縁から outline_width px の帯を先に塗り、そのあと中を埋める。
	// outline_inner：中が始まる時（0 = 帯が通ったすぐ後から、1 = 帯が全部塗られてから）
	bool outline_first = false;
	double outline_width = 6.0;
	double outline_inner = 1.0;

	// かたまりごとの遅延（S12）：形のつながりごとに、別の画像のように解く。
	// 点の x・y は、かたまりの中心からの位置（px）。自動ブリッジの代わりに、part_gap px までの隙間だけを橋でつなぐ
	bool split_parts = false;
	double part_gap = 0.0;
	// 分け方（S16）。色で分けるときは part_gap を使わず、かたまりどうしが触れる。color はアルファで割った後の色（0xRRGGBB、出力の大きさ）
	// 色で分けるときと、順番に色を使うとき（明るい順・暗い順）だけ渡す
	PartSplit part_split = PartSplit::Apart;
	Image<uint32_t> color;
	double part_color = 0.15;	 // 色の差（0〜1）
	double part_min_area = 0.0;	 // これより小さい色は、となりに入れる（出力の px）
	bool pack_parts = false;  // GPU に送る A に、始点の強さの代わりにかたまりの番号を入れる

	// 動きの跡（S15）：点に移動を付けたときの、点ごとの跡（動かない点は1つだけの跡）。空なら points を使う
	std::vector<Trail> trails;
	// 乱流ノイズに移動を付けたときの、時刻ごとの設定。空なら turbulence を使う
	std::vector<TurbulenceFrame> turbulence_frames;
	// S17。どれも、空なら移動なし
	std::vector<SeedFrame> seed_frames;		   // ノイズ・明るさ・辺（一方向）の始点。noise・value_*・edge_angle の代わりに使う
	std::vector<PoseFrame> source_poses;	   // レイヤー始点の置き方。このとき layer_value は、置き直す前の値
	std::vector<MapFrame> map_frames;		   // 境界で減速・形に沿う流れ
	bool move_border = false, move_flow = false;  // map_frames の、どちらに移動があるか
	std::vector<PoseFrame> map_poses;		   // 速度マップのレイヤーの置き方。このとき map_layer は、置き直す前の値
	Placement map_place;					   // 今のフレームの置き方（確認表示用。map_poses があるときだけ）
	std::vector<InfluenceFrame> influence_frames;
	bool trail_ratio = false;	 // 時刻が割合 u（進行度・時間の進め方）。「100%の t」が決まるまで繰り返し解く
	double trail_soft = 0.0;	 // 100%の t = 見えている所の T の最大 + これ（px）

	// 手描き・かけら（S15）。T を解いたあとに置き換える
	bool stroke_on = false;
	StrokeParams stroke;
	ShardParams shard;	// size が0なら使わない

	double scale = 1.0;	 // 計算解像度（0.5 = 1/2、1 = 等倍、2 = 2倍）。T は出力の px に直して返す
	bool need_geom = true;	 // 形の距離を作る（拡大縮小を使うとき。false なら geom_half は空）
	bool need_soft_edge = false;  // 形の距離に、縁の A でなめらかにする補正を付ける（水彩・つや。S12）
	bool need_view = true;	 // 確認表示用の画像（形・橋・速度マップの half）を作る（表示＝速度マップ・境界とブリッジ、下地＝速度マップのとき）
	double extend_px = 0.0;  // 形の外の T を延ばす距離（px。拡大する塗りがあるとき。0なら延ばさない）
};

// 始点に関係しない途中の結果（S8）。点を動かしただけなら、これを使い回して FMM から先だけ計算する
struct ArrivalField {
	int width = 0, height = 0;	// 出力の大きさ
	double scale = 1.0;			// 計算解像度。speed と reach はこの倍率の大きさ
	ImageF speed;	// F（速度マップを掛けた後。動く速度マップがあるときは、掛ける前）
	ImageF map_fixed;					  // 時間で変わらない速度マップ（動く速度マップがあるときだけ）
	std::shared_ptr<SpeedMotion> motion;  // 動く速度マップ（S15。無ければ nullptr）
	ImageF reach;	// 塗りが通れる所（形＋橋。点を通れる所へ動かすのに使う）
	bool has_geom = false;
	ImageF sd;		// 形の符号つき距離（has_geom のときだけ）
	Image<int16_t> gx, gy;
	ImageF soft;	// 縁の補正（need_soft_edge のときだけ。無ければ空）
	ImageF wall;	// 線画の線（出力の大きさ。無ければ空）。始点から先で線の所を埋めるのに使う
	ImageF band;	// 輪郭を先に（S10）：縁の帯（1 = 帯。計算解像度の大きさ。使わなければ空）
	Image<int32_t> part;	  // かたまりの番号（計算解像度の大きさ。使わなければ空。S12）
	std::vector<Part> parts;  // かたまり（計算解像度の px）
	std::vector<Source> loose;	// かたまりの数の上限を超えた形の始点
	bool touching = false;		// かたまりどうしが触れている（色で分けた。S16）
	std::vector<uint16_t> map_half;	 // 速度マップ（無ければ空）
	std::vector<uint16_t> shape_half, bridge_half;	// 確認表示用
	AutoBridgeStats bridges;
	std::vector<std::pair<std::string, double>> timings;
};

struct ArrivalOutput {
	PackedArrival packed;
	VisibleRange visible;	  // 見えている所の T・F の範囲
	std::vector<Part> parts;  // かたまり（出力の px。使わなければ空。S12）
	std::vector<VisibleRange> part_visible;	 // かたまりごとの、見えている所の範囲
	std::vector<double> full;  // 100%の t（かたまりごと。動きの跡を割合で解いたときだけ。S15）
	ShardMap shards;		   // かけら（使わなければ空。id は extra に移す）
	std::vector<uint16_t> extra;  // 手描きの線の濃さと、かけらの番号（ink_ps・shard_ps。どちらも使わなければ空）
	std::vector<uint16_t> geom_half;  // R 符号つき距離、G/B 近い形へのずれ、A 外は 延ばした T − 近い形の T・中は縁の補正（形の距離が無ければ空）
	FmmStats fmm;
	int moved = 0;	// 透明な所から動かした点の数
	std::vector<std::pair<std::string, double>> timings;  // 段階ごとの ms（ログと計測用）
};

// 始点に関係しない所（境界・橋・速度マップ・形の距離）
void compute_field(const ArrivalInput& in, ArrivalField& field, int threads);
// 始点から先（始点・FMM・外へ延ばす・詰める）。field は compute_field で同じ形から作った物
void compute_from_field(const ArrivalInput& in, const ArrivalField& field, ArrivalOutput& out, int threads);

// 両方を続けて行う。threads：並列に使うスレッドの数（1なら並列にしない）
void compute_arrival(const ArrivalInput& in, ArrivalField& field, ArrivalOutput& out, int threads);

// キャッシュが使うバイト数の目安
size_t field_bytes(const ArrivalField& field);
size_t arrival_bytes(const ArrivalOutput& out);

} // namespace af2
