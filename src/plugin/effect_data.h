// エフェクトごとのデータ（FLAG_USERDATA）
// func_create はオブジェクトと関係なく呼ばれることがあるので、ここでは小さい物だけを持つ
// GPUの物は描画時に作る
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <mutex>
#include <string>
#include <vector>

#include "core/fill_plan.h"
#include "core/grains.h"
#include "core/half.h"
#include "core/pipeline.h"
#include "core/progress_timeline.h"
#include "core/speed_table.h"
#include "gpu_cache.h"
#include "readback.h"

namespace af2 {

// T のキャッシュ（個別オブジェクトでは文字ごとに1つ）
struct ArrivalCache {
	uint64_t key = 0;
	bool valid = false;
	int width = 0, height = 0;
	PackedArrival packed;	   // GPU に送る形
	VisibleRange visible;	   // 見えている所の T・F の範囲（T の最大 = 進行度の100%、最小 = グラデーションのフィット）
	std::vector<Part> parts;   // かたまり（S12。使わなければ空）
	std::vector<VisibleRange> part_visible;	 // かたまりごとの範囲
	gpu::CachedTexture packed_gpu, geom_gpu;  // packed と geom_half を GPU に置いた物
	// 始点に関係しない途中の結果（点を動かしたときに使い回す。確認表示用の速度マップ・形・橋もここ）
	ArrivalField field;
	uint64_t field_key = 0;
	bool field_valid = false;
	std::vector<uint16_t> geom_half;  // 形の符号つき距離と近い形へのずれ（R, G, B。half × 4）
	// S15
	std::vector<double> full;		  // 100%の t（動きの跡を割合で解いたとき。かたまりごと）
	ShardMap shards;				  // かけら
	std::vector<uint16_t> extra;	  // かけらの番号と、手描きの線の濃さ
	gpu::CachedTexture extra_gpu;
	std::vector<GrainSite> grains;	  // 粒が出る所（かたまり・T の順）
	uint64_t grain_key = 0;
	readback::InputState input;		  // 入力の画像の要約（前のフレームと同じなら読み戻さない）
	uint64_t last_used = 0;
	size_t bytes = 0;  // このキャッシュの大きさ（上限の計算用）
};

// キャッシュの区別：描画するオブジェクトの固有ID（グループ制御・フィルタオブジェクトで複数の物を塗るとき）と個別オブジェクトの番号
using CacheId = std::pair<int64_t, int>;

// 全エフェクトのキャッシュの合計バイト数
inline std::atomic<size_t> g_cache_bytes{ 0 };
inline size_t cache_total_bytes() { return g_cache_bytes.load(); }

// 速度の積み上げ表のキャッシュ
struct SpeedCache {
	std::string key;
	SpeedTable table;
	bool from_track = false;  // false なら一定の速度で作った代わりの表
};

// 進行度の時間表のキャッシュ（進行度モード）
struct ProgressCache {
	std::string key;
	ProgressTimeline timeline;
	bool from_track = false;  // false なら読めなかった（前の動きに戻す）
};

// 進め方「時間」（S12）と退場（S16）のイージングの表
struct EaseCache {
	int mode = -1;
	double power = 0.0, duration = 0.0;
	ProgressTimeline timeline;
};

// 移動のあるトラックの、フレームごとの値（動きの跡。S15）
struct TrackSeries {
	std::string key;
	std::vector<double> values;
	bool moving = false;
};

// 相手のレイヤーの、フレームごとの置き方と、最後に読めた画像（動きの跡。S17）
struct PoseSeries {
	uint64_t key = 0;
	void* object = nullptr;	// 相手のオブジェクト（OBJECT_HANDLE）
	int frame = -1;				   // 最後に描いたフレーム
	std::vector<Placement> place;
	bool moving = false;
};
struct LayerMask {
	int layer = -1, channel = -1;
	uint64_t hash = 0;
	ImageF value;
};

struct EffectData {
	int64_t effect_id = 0;
	std::mutex mutex;
	bool object_logged = false;
	int last_margin = -1;  // 余白が変わったときだけログに出す（S0の確認用）
	double last_margin_inputs = -1.0;
	std::map<CacheId, ArrivalCache> arrival;
	size_t cache_bytes = 0;  // このエフェクトのキャッシュの合計
	SpeedCache speed;
	ProgressCache progress;
	EaseCache ease, exit_ease;	// 進め方「時間」と、退場（S16）
	std::map<const void*, TrackSeries> tracks;	// 設定項目ごと
	std::map<std::pair<int, int>, PoseSeries> poses;	// 使い道（LayerPurpose）と個別オブジェクトの番号ごと（S17）
	LayerMask layer_mask[3];
	uint64_t use_counter = 0;
	int last_layer[3] = { -1, -1, -1 }, last_layer_state[3] = { -2, -2, -2 };	 // 別レイヤーのログ用（始点、速度マップ、ブリッジ）
	int last_fill_layer[5] = { -1, -1, -1, -1, -1 }, last_fill_layer_state[5] = { -2, -2, -2, -2, -2 };	// 塗り方「レイヤー」のログ用（S9）
	int switch_state = 0;	// 絵の切りかえのログ用（読めた = 番号、読めない = −番号。S15）
	int place_state = 0;	// 別レイヤーの位置のログ用（S15。同じ番号）
	int backdrop_state = 0;	// 液体の屈折のログ用（0 = まだ、1 = 使えない、2 = 使えた。S13）
	int frame_base = -1;  // 速度を読むフレーム番号の基準（0 = オブジェクト基準、1 = シーン基準、-1 = 未定）

	// キャッシュの大きさを変える（合計も直す）。mutex を持って呼ぶ
	void set_bytes(ArrivalCache& c, size_t bytes) {
		cache_bytes = cache_bytes - c.bytes + bytes;
		g_cache_bytes -= c.bytes;
		g_cache_bytes += bytes;
		c.bytes = bytes;
	}
	~EffectData() { g_cache_bytes -= cache_bytes; }
};

} // namespace af2
