// 入力のアルファから T と確認表示用の画像を作る（CPU の処理をまとめた物。S8）
// engine.cpp と af2cli の bench が同じ処理を通るように、ここに置く
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/bridge.h"
#include "core/fmm.h"
#include "core/half.h"
#include "core/image.h"
#include "core/seeds.h"
#include "core/speed_map.h"

namespace af2 {

enum class SourceKind { Points = 0, Noise = 1, Layer = 2 };

struct ArrivalInput {
	ImageF alpha;  // 0〜1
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

	bool need_geom = true;	 // 形の距離を作る（拡大縮小を使うとき。false なら geom_half は空）
	double extend_px = 0.0;  // 形の外の T を延ばす距離（px。拡大する塗りがあるとき。0なら延ばさない）
};

struct ArrivalOutput {
	PackedArrival packed;
	float visible_t_max = 0.0f, visible_t_min = 0.0f;
	std::vector<uint16_t> map_half;	 // 速度マップ（無ければ空）
	std::vector<uint16_t> shape_half, bridge_half;
	std::vector<uint16_t> geom_half;  // R 符号つき距離、G/B 近い形へのずれ、A 延ばした T − 近い形の T
	FmmStats fmm;
	AutoBridgeStats bridges;
	int moved = 0;	// 透明な所から動かした点の数
	std::vector<std::pair<std::string, double>> timings;  // 段階ごとの ms（ログと計測用）
};

// threads：並列に使うスレッドの数（1なら並列にしない）
void compute_arrival(const ArrivalInput& in, ArrivalOutput& out, int threads);

// 1つのキャッシュが使うバイト数の目安
size_t arrival_bytes(const ArrivalOutput& out);

} // namespace af2
