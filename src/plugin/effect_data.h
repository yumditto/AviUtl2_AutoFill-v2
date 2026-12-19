// エフェクトごとのデータ（FLAG_USERDATA）
// func_create はオブジェクトと関係なく呼ばれることがあるので、ここでは小さい物だけを持つ
// GPUの物は描画時に作る。Tのキャッシュは S1 でここに足す
#pragma once
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/half.h"
#include "core/speed_table.h"

namespace af2 {

// T のキャッシュ（個別オブジェクトでは文字ごとに1つ）
struct ArrivalCache {
	uint64_t key = 0;
	bool valid = false;
	int width = 0, height = 0;
	PackedArrival packed;	   // GPU に送る形
	float visible_t_max = 0;  // 見えている所の T の最大（進行度の100%）
	float visible_t_min = 0;  // 見えている所の T の最小（グラデーションのフィット）
	std::vector<uint16_t> map_half;  // 速度マップ（0〜1、half。確認表示用。マップが無ければ空）
	std::vector<uint16_t> shape_half, bridge_half;	 // 境界の拡張をした形と橋（0〜1、half。確認表示用）
	std::vector<uint16_t> geom_half;  // 形の符号つき距離と近い形へのずれ（R, G, B。half × 4）
	uint64_t last_used = 0;
};

// 速度の積み上げ表のキャッシュ
struct SpeedCache {
	std::string key;
	SpeedTable table;
	bool from_track = false;  // false なら一定の速度で作った代わりの表
};

struct EffectData {
	int64_t effect_id = 0;
	std::mutex mutex;
	bool object_logged = false;
	int last_margin = -1;  // 余白が変わったときだけログに出す（S0の確認用）
	double last_margin_inputs = -1.0;
	std::map<int, ArrivalCache> arrival;  // キー：個別オブジェクトの番号
	SpeedCache speed;
	uint64_t use_counter = 0;
	int last_layer[3] = { -1, -1, -1 }, last_layer_state[3] = { -2, -2, -2 };	 // 別レイヤーのログ用（始点、速度マップ、ブリッジ）
	int frame_base = -1;  // 速度を読むフレーム番号の基準（0 = オブジェクト基準、1 = シーン基準、-1 = 未定）
};

} // namespace af2
