// 別のレイヤーと、後ろの画面を読む
#pragma once
#include <cstdint>

#include "core/image.h"
#include "effect_data.h"
#include "sdk.h"

namespace af2 {

// 別のレイヤーの置き方（S15）。この画像の px（中心から）→ レイヤーの画像の px（中心から）：(m0 m1; m2 m3) × 位置 ＋ (x, y)
struct Placement {
	bool on = false;  // false なら中心を合わせて等倍
	double m[4] = { 1, 0, 0, 1 };
	double x = 0.0, y = 0.0;
};
// 画面の位置のまま重なる置き方を求める。layer は画面に出ているレイヤー番号（1始まり）。読めないときは中心を合わせる（false）
bool layer_placement(FILTER_PROC_VIDEO* v, EffectData* d, int layer, Placement& out);
// 1ピクセルを縦横いくつに分けて読むか（相手を縮めて置くとき。1〜4）
int placement_samples(const Placement& p);

// 別レイヤーの画像を読む。値はアルファ、または輝度×アルファ（0〜1）
// layer は画面に出ているレイヤー番号（1始まり）。"layer:N" の N は0始まりなので1を引く（docs/05 #12）
// purpose：0 = 始点、1 = 速度マップ、2 = ブリッジ（ログとリソース名を分ける）
// hash には、置き方（place）も入れる
enum LayerPurpose { kLayerSource = 0, kLayerSpeedMap = 1, kLayerBridge = 2 };
bool read_layer(FILTER_PROC_VIDEO* v, EffectData* d, int purpose, int layer, int channel, const Placement& place, ImageF& value, uint64_t& hash);
// value を、place に合わせて w×h に置き直す（シェーダーの place_ps と同じ計算）。outside：レイヤーの画像の外の値
ImageF place_value(const ImageF& value, const Placement& place, int w, int h, float outside);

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
