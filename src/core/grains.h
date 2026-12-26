// 先端の粒（S15）：塗りが着いた所から、しずく・火花・紙ふぶきが飛ぶ
// 出る場所と時刻は T だけで決まる。動きは時刻の式で求めるので、どのフレームから見ても同じ絵になる
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "core/image.h"
#include "core/tiles.h"

namespace af2 {

// ui::GrainKind・ui::GrainTint と同じ番号
enum class GrainKind { Drop = 0, Spark, Paper };
enum class GrainTint { Fill = 0, Color, Mix };

struct GrainParams {
	double amount = 0.0;  // 量（1 = 100%。0 = 使わない）
	GrainKind kind = GrainKind::Drop;
	double size = 6.0;	  // px
	double distance = 60.0, fall = 60.0;  // 飛ぶ距離、落ちる距離（px）
	double life = 0.8;		  // 消えるまでの秒
	double spread_deg = 90.0; // 進む向きを中心に、散らばる角度
	GrainTint tint = GrainTint::Fill;
	float color[3] = { 1.0f, 1.0f, 1.0f };
	uint32_t seed = 0;
};

// 粒が出る所
struct GrainSite {
	float x = 0.0f, y = 0.0f, t = 0.0f;
	float dx = 1.0f, dy = 0.0f;	 // 先端が進む向き
	int part = 0;
	float rand[4] = {};
};
constexpr size_t kMaxGrainSites = 40000;
constexpr int kMaxLiveGrains = 6000;

// 形の中に、量と大きさで決まる間隔で並べる。かたまりの番号、T の順に並べて返す
// alpha：アルファ（0〜255）。solid 以上の所から出る。t_of(i)：ピクセル i の T（届かない所は kNever）、part_of(i)：かたまりの番号
void grain_sites(const uint8_t* alpha, int width, int height, const std::function<float(size_t)>& t_of, const std::function<int(size_t)>& part_of,
				 const GrainParams& p, std::vector<GrainSite>& out, int solid = 128);

struct GrainLive {
	int site = 0;
	double age = 0.0;  // 出てからの秒
	bool own = false;  // true なら、塗りの色を rgb から取る（退場の粒は、出た所の塗りがもう消えているので。S16）
	float rgb[3] = { 1.0f, 1.0f, 1.0f };
};
// GPU に送る表。粒1つに4つ（幅 1024）
//   0：中心（X・Y を 64 で割った数と余り）  1：R・G = 長い方の半分の長さと向き（px）、B = 短い方の半分、A = 不透明度
//   2：出た所（色を読む位置。0 と同じ形）    3：RGB = 色（塗りの色のときは掛ける数）、A = 1 なら塗りの色を使う
struct GrainFrame {
	std::vector<uint16_t> data;
	int rows = 0, count = 0;
	TileTable tiles;
};
void pose_grains(const std::vector<GrainSite>& sites, const std::vector<GrainLive>& live, const GrainParams& p, int width, int height, GrainFrame& out);

// 粒が形の外に出る最大の距離（px）。余白の計算に使う
double grain_reach(const GrainParams& p);

} // namespace af2
