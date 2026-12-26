// 設定項目の定義（docs/02_設定項目.md と対応）
#pragma once
#include <cstdint>
#include <vector>

#include "sdk.h"

namespace af2::ui {

constexpr int kMaxPoints = 5;
constexpr int kMaxFills = 5;
constexpr int kGradientColors = 8;

// 選択肢の値
enum Drive { kDriveSpeed = 0, kDriveProgress = 1, kDriveTime = 2 };
// core/ease.h の Ease と同じ番号
enum EaseMode { kEaseLinear = 0, kEaseIn = 1, kEaseOut = 2, kEaseInOut = 3 };
// core/parts.h の PartOrder と同じ番号
enum PartOrderUi {
	kPartLeft = 0, kPartRight, kPartTop, kPartBottom, kPartCenter, kPartOutside, kPartLarge, kPartSmall, kPartRandom, kPartBright, kPartDark
};
enum Source { kSourcePoints = 0, kSourceNoise = 1, kSourceLayer = 2, kSourceEdge = 3, kSourceBrightness = 4 };
enum View { kViewResult = 0, kViewSeeds = 1, kViewSpeedMap = 2, kViewBorders = 3, kViewArrival = 4 };
// core/color_channel.h の ColorChannel と同じ番号
enum Channel { kChannelAlpha = 0, kChannelLuma = 1, kChannelRed = 2, kChannelGreen = 3, kChannelBlue = 4, kChannelSaturation = 5 };
enum EdgeKind { kEdgeDirection = 0, kEdgeOutline = 1 };
enum WallMode { kWallNone = 0, kWallDark = 1, kWallBright = 2 };
// core/char_order.h の CharOrder と同じ番号
enum CharOrderUi { kOrderForward = 0, kOrderBackward = 1, kOrderRandom = 2, kOrderFromCenter = 3, kOrderFromOutside = 4 };
enum Outline { kOutlineAlpha = 0, kOutlineEdges = 1 };
enum FillMode { kFillOriginal = 0, kFillColor = 1, kFillGradient = 2, kFillLayer = 3 };
enum GradientMapping { kMapTrail = 0, kMapAge = 1, kMapFit = 2 };
// core/color_space.h の ColorSpace と同じ番号（S17）
enum GradientSpace { kSpaceRgb = 0, kSpaceLinear = 1, kSpaceOkLab = 2, kSpaceOkLch = 3, kSpaceHsv = 4, kSpaceHsvLong = 5 };
enum Blend {
	kBlendNormal = 0, kBlendAdd, kBlendSub, kBlendMul, kBlendScreen, kBlendOverlay,
	kBlendLighten, kBlendDarken, kBlendDiff, kBlendSilhouette, kBlendStencil
};
enum Composite { kCompositeNone = 0, kCompositeInput = 1, kCompositeSpeedMap = 2 };
enum Resolution { kResHalf = 0, kResFull = 1, kResDouble = 2 };
enum OutputMode { kOutputResult = 0, kOutputMask = 1, kOutputMaskBlack = 2 };
// 先端の光（S13）：どの先端を光らせるか、光の色
enum LightFront { kFrontNow = 0, kFrontAll = 1, kFrontFill1 = 2 };
enum LightTint { kTintColor = 0, kTintFill = 1 };
// 液体が透ける物（S13）：後ろの画面を読んで曲げる／透かすだけ
enum LiquidBack { kBackScreen = 0, kBackNone = 1 };
// S15
enum LayerPlace { kPlaceCenter = 0, kPlaceScreen = 1 };		   // 別のレイヤーの置き方：中心を合わせる／画面の位置のまま
enum SwitchBase { kSwitchErase = 0, kSwitchKeep = 1 };		   // 絵の切りかえ：元の絵を、塗られた所から消す／そのまま残す
enum ShardShape { kShardCrack = 0, kShardHex, kShardSquare, kShardTriangle };  // core/shards.h の ShardShape と同じ番号
enum ShardMotion { kShardOpen = 0, kShardFly = 1 };
enum GrainKind { kGrainDrop = 0, kGrainSpark = 1, kGrainPaper = 2 };
enum GrainTint { kGrainFill = 0, kGrainColor = 1, kGrainMix = 2 };	// 塗りの色／選んだ色／色とりどり
// 退場（S16）：通った順に消える／出てきた動きを巻き戻す
enum ExitKind { kExitNone = 0, kExitFollow = 1, kExitRewind = 2 };
// 分割ディレイの分け方（S16）。core/color_parts.h の PartSplit と同じ番号
enum PartSplitUi { kSplitApart = 0, kSplitColor = 1, kSplitSameColor = 2 };
enum LoopMode { kLoopNone = 0, kLoopRepeat = 1, kLoopPingPong = 2 };
// core/fill.h の TipPattern と同じ番号
enum TipPatternUi { kTipDots = 0, kTipDither = 1, kTipLines = 2 };

// 線ブリッジのデータ（FILTER_ITEM_DATA、16KB以下）
struct BridgeLines {
	static constexpr int kMaxLines = 64;
	struct Line {
		float x0, y0, x1, y1;  // オブジェクト座標
	};
	int version = 1;
	int count = 0;
	Line lines[kMaxLines] = {};
};

struct PointItems {
	FILTER_ITEM_TRACK* x;
	FILTER_ITEM_TRACK* y;
	FILTER_ITEM_TRACK* radius;
	FILTER_ITEM_TRACK* delay;
};

struct FillItems {
	FILTER_ITEM_CHECK* on;		   // オフなら描かない（S15）
	FILTER_ITEM_SELECT* mode;
	FILTER_ITEM_COLOR* color;
	FILTER_ITEM_COLOR_LIST<kGradientColors>* gradient;
	FILTER_ITEM_SELECT* space;	   // グラデーションの色空間（S17）
	FILTER_ITEM_SELECT* mapping;
	FILTER_ITEM_TRACK* layer;	   // 塗り方「レイヤー」の番号（S9）
	FILTER_ITEM_CHECK* tile;	   // レイヤーの画像を並べる
	FILTER_ITEM_TRACK* duration;
	FILTER_ITEM_TRACK* start;
	FILTER_ITEM_TRACK* end;
	FILTER_ITEM_TRACK* repeat;
	FILTER_ITEM_TRACK* grow;
	FILTER_ITEM_TRACK* blur;
	FILTER_ITEM_TRACK* displace;
	FILTER_ITEM_TRACK* displace_size;
	FILTER_ITEM_TRACK* seed;
	FILTER_ITEM_CHECK* keep_shape;
	FILTER_ITEM_SELECT* order;
	FILTER_ITEM_SELECT* blend;
	FILTER_ITEM_TRACK* opacity;
};

struct Items {
	// 基本
	FILTER_ITEM_SELECT* drive;
	FILTER_ITEM_TRACK* speed;
	FILTER_ITEM_TRACK* progress;
	FILTER_ITEM_TRACK* ease_duration;  // 進め方「時間」（S12）
	FILTER_ITEM_SELECT* ease_mode;
	FILTER_ITEM_TRACK* ease_power;
	FILTER_ITEM_SELECT* source;
	FILTER_ITEM_SELECT* point_count;
	PointItems point[kMaxPoints];
	FILTER_ITEM_TRACK* border_strength;
	FILTER_ITEM_CHECK* reverse;	 // 逆再生（S9）
	FILTER_ITEM_CHECK* trail;	 // 動きの跡を残す（S15）
	FILTER_ITEM_SELECT* loop;	 // ループ（S10）
	FILTER_ITEM_TRACK* loop_period;
	FILTER_ITEM_SELECT* fill_count;
	FILTER_ITEM_SELECT* view;
	// 退場（S16）
	FILTER_ITEM_SELECT* exit_kind;
	FILTER_ITEM_TRACK* exit_length;
	FILTER_ITEM_SELECT* exit_ease;
	FILTER_ITEM_TRACK* exit_power;

	// ノイズ始点
	FILTER_ITEM_TRACK* noise_duration;
	FILTER_ITEM_TRACK* noise_complexity;
	FILTER_ITEM_TRACK* noise_evolution;
	FILTER_ITEM_TRACK* noise_scale;
	FILTER_ITEM_TRACK* noise_x;
	FILTER_ITEM_TRACK* noise_y;
	FILTER_ITEM_TRACK* noise_contrast;
	FILTER_ITEM_TRACK* noise_seed;

	// レイヤー始点
	FILTER_ITEM_TRACK* source_layer;
	FILTER_ITEM_SELECT* source_channel;

	// 辺始点（S9）
	FILTER_ITEM_SELECT* edge_kind;
	FILTER_ITEM_TRACK* edge_angle;

	// 明るさ始点（S9）
	FILTER_ITEM_SELECT* value_channel;
	FILTER_ITEM_TRACK* value_duration;
	FILTER_ITEM_TRACK* value_contrast;
	FILTER_ITEM_CHECK* value_invert;
	// 分割ディレイ（S12）
	FILTER_ITEM_CHECK* parts_on;
	FILTER_ITEM_SELECT* part_split;	 // 分け方（S16）
	FILTER_ITEM_TRACK* part_color;	 // 色の差（%）
	FILTER_ITEM_TRACK* part_min;	 // 小さい色をまとめる（px）
	FILTER_ITEM_TRACK* part_delay;
	FILTER_ITEM_SELECT* part_order;
	FILTER_ITEM_TRACK* part_seed;
	FILTER_ITEM_TRACK* part_gap;

	// 輪郭を先に（S10）
	FILTER_ITEM_CHECK* outline_first;
	FILTER_ITEM_TRACK* outline_width;
	FILTER_ITEM_TRACK* outline_inner;

	// 手描き（S15）
	FILTER_ITEM_CHECK* stroke_on;
	FILTER_ITEM_TRACK* stroke_width;
	FILTER_ITEM_TRACK* stroke_gap;
	FILTER_ITEM_TRACK* stroke_angle;
	FILTER_ITEM_TRACK* stroke_rough;
	FILTER_ITEM_TRACK* stroke_grain;
	FILTER_ITEM_CHECK* stroke_settle;
	FILTER_ITEM_TRACK* stroke_seed;

	// 速度マップ
	FILTER_ITEM_TRACK* map_influence;
	FILTER_ITEM_CHECK* map_border;
	FILTER_ITEM_TRACK* map_border_blur;
	FILTER_ITEM_TRACK* map_border_erode;
	FILTER_ITEM_CHECK* map_flow;
	FILTER_ITEM_CHECK* map_turbulence;
	FILTER_ITEM_TRACK* map_layer;
	FILTER_ITEM_SELECT* map_channel;
	FILTER_ITEM_CHECK* map_image;			// 元画像の明るさ・色（S9）
	FILTER_ITEM_SELECT* map_image_channel;

	// 形に沿う流れ
	FILTER_ITEM_SELECT* flow_outline;
	FILTER_ITEM_TRACK* flow_threshold;
	FILTER_ITEM_TRACK* flow_smoothness;
	FILTER_ITEM_TRACK* flow_lines;
	FILTER_ITEM_TRACK* flow_line_width;
	FILTER_ITEM_TRACK* flow_inset;
	FILTER_ITEM_TRACK* flow_softness;
	FILTER_ITEM_CHECK* flow_invert;

	// 乱流ノイズ
	FILTER_ITEM_TRACK* turb_complexity;
	FILTER_ITEM_TRACK* turb_evolution;
	FILTER_ITEM_TRACK* turb_scale;
	FILTER_ITEM_TRACK* turb_brightness;
	FILTER_ITEM_TRACK* turb_contrast;
	FILTER_ITEM_TRACK* turb_seed;

	// 境界とブリッジ
	FILTER_ITEM_TRACK* border_expand;
	FILTER_ITEM_SELECT* wall_mode;	   // 線画の線を境界に（S9）
	FILTER_ITEM_TRACK* wall_threshold;
	FILTER_ITEM_CHECK* bridge_auto;
	FILTER_ITEM_TRACK* bridge_max_distance;
	FILTER_ITEM_CHECK* bridge_lines;
	FILTER_ITEM_TRACK* bridge_layer;
	FILTER_ITEM_SELECT* bridge_channel;
	FILTER_ITEM_TRACK* bridge_thickness;
	FILTER_ITEM_DATA<BridgeLines>* bridge_data;

	// 塗り1〜5
	FillItems fill[kMaxFills];
	FILTER_ITEM_SELECT* move_fill;	// 「上に重ねる」「下に重ねる」ボタンで動かす塗り（S15）

	// 絵の切りかえ（S15）
	FILTER_ITEM_TRACK* switch_layer;
	FILTER_ITEM_SELECT* switch_base;

	// 先端の光（S13）
	FILTER_ITEM_TRACK* light_amount;
	FILTER_ITEM_SELECT* light_front;
	FILTER_ITEM_COLOR* light_core;
	FILTER_ITEM_SELECT* light_tint;
	FILTER_ITEM_COLOR* light_color;
	FILTER_ITEM_TRACK* light_width;
	FILTER_ITEM_TRACK* light_tail;
	FILTER_ITEM_TRACK* light_spread;
	FILTER_ITEM_TRACK* light_spill;
	FILTER_ITEM_TRACK* light_spark;
	FILTER_ITEM_TRACK* light_spark_size;
	FILTER_ITEM_TRACK* light_spark_speed;
	FILTER_ITEM_TRACK* light_streak;
	FILTER_ITEM_TRACK* light_streak_length;
	FILTER_ITEM_TRACK* light_streak_angle;
	FILTER_ITEM_SELECT* light_streak_lines;
	FILTER_ITEM_TRACK* light_seed;

	// 先端のゆらぎ（S9）
	FILTER_ITEM_TRACK* wobble_amount;
	FILTER_ITEM_TRACK* wobble_size;
	FILTER_ITEM_TRACK* wobble_speed;
	FILTER_ITEM_TRACK* wobble_seed;
	// 先端の網点（S10）
	FILTER_ITEM_TRACK* tip_width;
	FILTER_ITEM_TRACK* tip_size;
	FILTER_ITEM_TRACK* tip_angle;
	FILTER_ITEM_SELECT* tip_pattern;
	// 先端の縁取り（S10）
	FILTER_ITEM_TRACK* line_width;
	FILTER_ITEM_COLOR* line_color;
	FILTER_ITEM_TRACK* line_glow;
	FILTER_ITEM_TRACK* line_opacity;

	// 先端のゆがみ（S12）
	FILTER_ITEM_TRACK* warp_amount;
	FILTER_ITEM_TRACK* warp_width;
	FILTER_ITEM_TRACK* warp_size;
	FILTER_ITEM_TRACK* warp_speed;
	FILTER_ITEM_TRACK* warp_seed;
	// かけら（S15）
	FILTER_ITEM_TRACK* shard_size;
	FILTER_ITEM_SELECT* shard_shape;
	FILTER_ITEM_SELECT* shard_motion;
	FILTER_ITEM_TRACK* shard_width;
	FILTER_ITEM_TRACK* shard_distance;
	FILTER_ITEM_TRACK* shard_spin;
	FILTER_ITEM_TRACK* shard_vary;
	FILTER_ITEM_TRACK* shard_seed;
	// 先端の粒（S15）
	FILTER_ITEM_TRACK* grain_amount;
	FILTER_ITEM_SELECT* grain_kind;
	FILTER_ITEM_TRACK* grain_size;
	FILTER_ITEM_TRACK* grain_distance;
	FILTER_ITEM_TRACK* grain_fall;
	FILTER_ITEM_TRACK* grain_life;
	FILTER_ITEM_TRACK* grain_spread;
	FILTER_ITEM_SELECT* grain_tint;
	FILTER_ITEM_COLOR* grain_color;
	FILTER_ITEM_TRACK* grain_seed;
	// 水彩（S12）
	FILTER_ITEM_TRACK* water_amount;
	FILTER_ITEM_TRACK* water_bleed;
	FILTER_ITEM_TRACK* water_pool;
	FILTER_ITEM_TRACK* water_mottle;
	FILTER_ITEM_TRACK* water_size;
	FILTER_ITEM_TRACK* water_seed;
	// 液体（S12。透明度・屈折は S13）
	FILTER_ITEM_TRACK* gloss_amount;
	FILTER_ITEM_TRACK* gloss_round;
	FILTER_ITEM_TRACK* gloss_angle;
	FILTER_ITEM_TRACK* gloss_shine;
	FILTER_ITEM_TRACK* gloss_clear;
	FILTER_ITEM_TRACK* gloss_refract;
	FILTER_ITEM_SELECT* gloss_back;

	// 全体
	FILTER_ITEM_TRACK* edge_blur;
	FILTER_ITEM_TRACK* exposure;
	FILTER_ITEM_SELECT* composite;
	FILTER_ITEM_SELECT* layer_place;  // 別のレイヤーの置き方（S15）
	FILTER_ITEM_SELECT* output;	 // 出力（S10）：結果／マスク／マスク（黒地）
	FILTER_ITEM_TRACK* char_delay;
	FILTER_ITEM_SELECT* char_order;	 // 文字の順番（S9）
	FILTER_ITEM_TRACK* char_seed;

	// 品質
	FILTER_ITEM_SELECT* resolution;
	FILTER_ITEM_CHECK* antialias;
	FILTER_ITEM_CHECK* preview_input;

	// プリセット
	FILTER_ITEM_SELECT* preset;
};

// 最初の呼び出しで全項目を作る。以後は同じものを返す
const Items& items();

// 「初期値に戻す」ボタンで書き戻す項目（グループごと）。値は項目を作ったときの値
struct ResetItem {
	enum Kind { kTrack, kSelect, kCheck, kColor, kColorList, kData } kind;
	void* item;
	double number = 0.0;	// トラック・選択・チェック
	uint32_t color = 0;		// 色（0xRRGGBB）
	uint8_t alpha = 255;
};
struct ResetGroup {
	LPCWSTR name = nullptr;	// グループの名前
	std::vector<ResetItem> items;
};
constexpr int kMaxResetGroups = 32;
// index 番目の「初期値に戻す」ボタンのグループ（無ければ nullptr）
const ResetGroup* reset_group(int index);

// FILTER_PLUGIN_TABLE::items に渡す null 終端のリスト
void** item_list();

// 項目の数（値を持つ物・グループ・区切り・ボタン・非表示ルールを含む）
int item_count();

} // namespace af2::ui
