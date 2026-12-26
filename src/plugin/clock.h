// 時刻と t の対応（速度・進行度・時間の進め方）。トラックをフレームごとに読む
#pragma once
#include <functional>
#include <vector>

#include "core/progress_timeline.h"
#include "core/speed_table.h"
#include "core/trail.h"
#include "effect_data.h"
#include "sdk.h"
#include "settings.h"

namespace af2 {

double fps_of(const FILTER_PROC_VIDEO* v);

// 速度の積み上げ表（速度モード）。速度の設定文字列・区間・fps・長さ・露出が同じなら作り直さない
const SpeedTable& speed_table(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s);

// 今の時刻の求め方（速度・進行度・時間）。秒はオブジェクトの先頭からの秒、full は進行度100%の t
struct Now {
	double t = 0.0, sec = 0.0;
};
struct FrameClock {
	// delay 秒だけ遅れて始まる物の、今。spread：同じ画像の中の遅れの最大（かたまりごとの遅延。巻き戻しを始める時刻に使う）
	std::function<Now(double delay, double full, double spread)> now;
	std::function<double(double sec, double full)> t_at;		  // その秒の t（今より前）
	std::function<double(double t, double full)> sec_at;		  // t に届いた秒
	bool per_full = false;	// t と秒の対応が full で変わる（進行度の表・時間）
	double frame_sec = 0.0, clip_sec = 0.0;	 // 今のフレームと最後のフレームの秒（オブジェクトの先頭から。逆再生なら逆から）。S16
};

// 退場のイージングの表（S16）。0〜1 を進行度に直す
const ProgressTimeline& exit_timeline(EffectData* d, const Settings& s);

FrameClock make_clock(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s, const SpeedTable& table);

// 動きの跡（S15）：始点と速度マップに移動があるときの、フレームごとの値と時刻。動かない物は空
struct Motion {
	std::vector<Trail> trails;				  // 点ごと（動かない点は1つだけ）。connect_trail を通す前
	std::vector<TurbulenceFrame> turbulence;  // 2つ以上
	// S17。どれも2つ以上
	std::vector<SeedFrame> seeds;			  // ノイズ・明るさ・辺（一方向）の始点
	std::vector<PoseFrame> source_poses;	  // レイヤー始点の位置
	std::vector<MapFrame> maps;				  // 境界で減速・形に沿う流れ
	bool move_border = false, move_flow = false;
	std::vector<PoseFrame> map_poses;		  // 速度マップのレイヤーの位置
	std::vector<InfluenceFrame> influence;	  // 影響度
	bool ratio = false;						  // 時刻が割合（進行度・時間）
};
// delay：このオブジェクトの遅延（秒。オブジェクト毎の遅延）。別のレイヤーは画面の時刻で動くので、その分ずらす
Motion read_motion(FILTER_PROC_VIDEO* v, EffectData* d, const Settings& s, const FrameClock& clock, const std::function<double(double)>& sec_to_t, double delay);
// キャッシュのキー用。始点の分と、速度マップの分
uint64_t source_motion_hash(const Motion& m);
uint64_t map_motion_hash(const Motion& m);

} // namespace af2
