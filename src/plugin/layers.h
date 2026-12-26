// 別のレイヤーと、後ろの画面を読む
#pragma once
#include <cstdint>

#include "core/image.h"
#include "core/placement.h"
#include "core/seed_trail.h"
#include "effect_data.h"
#include "sdk.h"

namespace af2 {

// 画面の位置のまま重なる置き方を求める。layer は画面に出ているレイヤー番号（1始まり）。読めないときは中心を合わせる（false）
bool layer_placement(FILTER_PROC_VIDEO* v, EffectData* d, int layer, Placement& out);

// 相手のレイヤーの位置に移動があるときの、オブジェクトのフレームごとの置き方（S17）。相手が画面に無いフレームは on = false。
// 動かないときと、読めないときは nullptr。purpose：kLayerSource か kLayerSpeedMap
// screen：画面の位置のまま重ねる。false なら中心を合わせる（相手が途中で出たり消えたりするときだけ使う）
const std::vector<Placement>* layer_poses(FILTER_PROC_VIDEO* v, EffectData* d, int purpose, int layer, bool screen, double fps);

// 別レイヤーの画像を読む。値はアルファ、または輝度×アルファ（0〜1）
// layer は画面に出ているレイヤー番号（1始まり）。"layer:N" の N は0始まりなので1を引く（docs/05 #12）
// purpose：0 = 始点、1 = 速度マップ、2 = ブリッジ（ログとリソース名を分ける）
// hash には、置き方（place）も入れる
enum LayerPurpose { kLayerSource = 0, kLayerSpeedMap = 1, kLayerBridge = 2 };
// keep：読めないとき（相手のオブジェクトが終わった後など）は、最後に読めた画像を使う（動きの跡。S17）
bool read_layer(FILTER_PROC_VIDEO* v, EffectData* d, int purpose, int layer, int channel, const Placement& place, bool keep, ImageF& value, uint64_t& hash);
// 絵の切りかえ（S15）の、次の絵。kNextRaw に写してある（使い終わったら解放する）
constexpr LPCWSTR kNextRaw = L"resource:af2_next_raw";
struct SwitchImage {
	bool on = false;
	int width = 0, height = 0;
	Placement place;
	// 次の絵がこの画像（w×h）からはみ出す分（片側の px）
	void overhang(int w, int h, int& x, int& y) const;
};
SwitchImage read_switch_layer(FILTER_PROC_VIDEO* v, EffectData* d, int layer, int place_mode);

// 透明な液体の後ろに見える絵（S13）。フレームバッファの写しと、この画像の px → 写しの px の変換
struct Backdrop {
	float matrix[4] = { 1, 0, 0, 1 };  // xx xy yx yy。画像の中心からの位置に掛ける
	float pos[2] = { 0, 0 };		   // 画像の中心が、写しのどこに来るか
};
// 使えないときは false（透かすだけになる）
bool copy_backdrop(FILTER_PROC_VIDEO* v, EffectData* d, LPCWSTR name, Backdrop& out);

} // namespace af2
