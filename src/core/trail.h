// 動きの跡（S15）：始点や速度マップに移動を付けたとき、通った時刻ごと T に入れる
//   始点：点が通った跡の全部を、通った時刻に始まる始点にする。塗られた所は、点が離れても戻らない
//   乱流ノイズ：先端がその場所に着いた時の模様で速さを決める
// 時刻は t か、進行度・時間の進め方では割合 u（0〜1）で持つ。u は「100%の t」が決まってから t = u × 100%の t に直す
#pragma once
#include <vector>

#include "core/fmm.h"
#include "core/image.h"
#include "core/parts.h"
#include "core/placement.h"
#include "core/seed_trail.h"
#include "core/speed_map.h"

namespace af2 {

struct TrailPoint {
	double x = 0.0, y = 0.0, radius = 0.0;	// 始点と同じ座標（px）
	double t = 0.0, u = 0.0;				// 始まる t = t + u × 100%の t
};
using Trail = std::vector<TrailPoint>;	// 点1つの跡（古い順）

// フレームごとの位置をつなぐ。すきまが空かないように、半径の1/4（最小1px）ごとに点を足し、動いていない所は最初の1つだけ残す
// max_points：足す点の数の上限（超えるときは間隔を広げる）
Trail connect_trail(const Trail& frames, size_t max_points = 20000);

// 跡を始点に直す。mask：通れる所（≧ 0.5）。full：100%の t（かたまりごとに1つ、分けないときは1つ）
// 形に触れない所の点は、T に効かないのでそのままにする（境界が弱いときは、形の外からも広がる）。
// 1つも触れない跡は、最初の点をいちばん近い所へ動かす。moved：動かした数
// かたまりごとのときは、x・y をかたまりの中心からの位置として、かたまりの全部に置く
std::vector<Source> trail_sources(const ImageF& mask, const std::vector<Trail>& trails, const std::vector<double>& full,
								  const Image<int32_t>* part, const std::vector<Part>& parts, int* moved = nullptr);

// 点が先端より速く動いた所の、先端の速さ（T の傾きの逆数）を speed に入れる。
// 入れないと、px に直した先端までの距離が短くなり、点の進む側の縁がぼける
void trail_edge_speed(const ImageF& t, const Image<int32_t>* part, ImageF& speed, int threads);

// 乱流ノイズに移動を付けたときの、時刻ごとの値
struct TurbulenceFrame {
	double t = 0.0, u = 0.0;  // 時刻（TrailPoint と同じ）
	TurbulenceParams params;
};

// 影響度に移動を付けたときの、時刻ごとの値（S17）
struct InfluenceFrame {
	TrailTime at;
	double influence = 100.0;  // %
};
// 境界で減速・形に沿う流れに移動を付けたときの、時刻ごとの値（S17）
struct MapFrame {
	TrailTime at;
	BorderSlowParams border;
	FlowParams flow;
};

// 時間で変わる速度マップ。FMM の中で、先端が着いた時の値を読む
class SpeedMotion {
public:
	// width・height：計算する大きさ。frames は時刻の順。influence：影響度（%）
	SpeedMotion(int width, int height, const std::vector<TurbulenceFrame>& frames, double influence, int threads);
	// 画像ごとの速度マップ（計算する大きさ。時刻の順）と、影響度。どちらも空なら使わない（S17）
	void set_maps(const std::vector<TrailTime>& at, std::vector<Image<uint16_t>> maps);
	void set_influence(const std::vector<InfluenceFrame>& frames);
	// 動くレイヤーの速度マップ（S17）。value：置き直す前の値。height：計算する大きさ。scale：計算解像度の倍率
	void set_layer(const ImageF& value, const std::vector<PoseFrame>& frames, int height, double scale);
	void set_fixed(const ImageF* map) { fixed_ = map; }				  // 時間で変わらないマップ（無ければ1）
	void set_part(const Image<int32_t>* part) { part_ = part; }		  // かたまりの番号
	void set_full(const std::vector<double>& full, double scale);	  // 100%の t（出力の px）と計算解像度の倍率
	// ピクセル (x, y) の、T = t のときの速さに掛ける数
	float factor(int x, int y, float t) const;
	size_t bytes() const;

private:
	int width_ = 0, grid_w_ = 0;
	double step_ = 1.0, k_ = 0.0;
	bool ratio_ = false;			 // 時刻が割合 u
	// 値を持つ時刻。使う間だけ、時刻の順に並べておく
	struct Track {
		std::vector<float> at;
		double last = 0.0;
		// 次の時刻を足す。足せたら true。同じ時刻（始まる前に動いた分）なら false で、replace に最初の値を置きかえるかを入れる
		bool add(const TrailTime& time, bool& replace);
		// 時刻をはさむ2つと、その間の割合
		void find(float time, size_t& a, size_t& b, float& w) const;
	};
	Track grid_time_, map_time_, power_time_, layer_time_;
	std::vector<ImageF> maps_;		 // 乱流ノイズ：粗い格子の値（0〜1）
	std::vector<Image<uint16_t>> full_maps_;  // 画像ごとの値（65535 = 1）
	std::vector<float> powers_;		 // 影響度から決まる k
	ImageF layer_;					 // レイヤーの値と、時刻ごとの置き方（計算する大きさの、左上からの px → layer_ の px）
	std::vector<Placement> places_;
	float layer_value(const Placement& p, int x, int y) const;
	std::vector<float> to_time_;	 // T → 時刻の単位（かたまりごと）
	const ImageF* fixed_ = nullptr;
	const Image<int32_t>* part_ = nullptr;
};

// base（速度マップを掛ける前の速さ）に、T の時の速度マップを掛けた速さ
void motion_speed(const ImageF& base, const SpeedMotion& motion, const ImageF& t, ImageF& out, int threads);

} // namespace af2
