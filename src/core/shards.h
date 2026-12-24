// かけら（S15）：絵を小さく割り、かけらごとにまとめて出す
// T はかけらの中で1つの値になる。動き（開く・飛んでくる）は、かけらの T からの進み具合で決まる
#pragma once
#include <cstdint>
#include <vector>

#include "core/image.h"
#include "core/tiles.h"

namespace af2 {

// ui::ShardShape と同じ番号
enum class ShardShape { Crack = 0, Hex, Square, Triangle };

constexpr double kMaxShards = 60000.0;	// 画像1つのかけらの数の目安。超えるときは大きさを広げる

struct ShardParams {
	double size = 0.0;	 // 大きさ（px。0 = 使わない。細かすぎる値は split_shards が広げる）
	ShardShape shape = ShardShape::Crack;
	double width = 100.0;	// 動き始めてから落ち着くまでの t（px）
	double vary = 0.0;		// 始まりのばらつき（0〜1。width に対する割合）
	uint32_t seed = 0;
};

struct Shard {
	float t = 0.0f;			  // 動き始める T
	float x = 0.0f, y = 0.0f; // 中心（画像の px）
	float reach = 0.0f;		  // 中心からいちばん遠いピクセルまで（px）
	int part = 0;			  // かたまりの番号
	float rand[3] = {};		  // 0〜1（回る向きと量、飛ぶ向き、速さのばらつき）
};

struct ShardMap {
	int width = 0, height = 0;
	std::vector<Shard> shards;	// 0番から。画像の番号は1つ足した値（0 = かけらの外）
	std::vector<uint16_t> id;	// GPU に送る番号の画像（R・G = 番号を 1024 で割った数と余り）
};

// alpha の形を割り、t をかけらごとの1つの値（平均＋ばらつき）に、speed を1に置き換える
// 届かない所・形の外はそのまま。part：かたまりの番号（使わないときは nullptr。別のかたまりにまたがるかけらは分ける）
void split_shards(const ImageF& alpha, const Image<int32_t>* part, const ShardParams& p, ImageF& t, ImageF& speed, ShardMap& out, int threads);

struct ShardPose {
	double spin_deg = 0.0;	// 回る最大の角度
	double distance = 0.0;	// 飛んでくる距離（px）
	bool fly = false;		// false = その場で開く
	double width = 100.0;	// 落ち着くまでの t
};
// かけらが、いちばん遠くで画像の外へ出る量（px）。w×h：画像の大きさ
double shard_reach(const ShardParams& p, const ShardPose& pose, int w, int h);

// 今のかけらの様子。GPU に送る表を作る
//   cells：かけら1つに2つ（幅 1024）。1つ目：R = 状態（0 = まだ、0〜1 = 動いている間の濃さ、2 = 落ち着いた）、G・B = 向き（cos・sin）、A = 倍率
//          2つ目：R・G = 中心の X、B・A = 中心の Y（64 で割った数と余り）
//   move：動いているかけら1つに1つ。R・G = かけらの番号、B・A = ずれ（px）。tiles の番号はこの並び
struct ShardFrame {
	std::vector<uint16_t> cells, move;
	int cell_rows = 0, move_rows = 0, moving = 0;
	TileTable tiles;
	bool settled = false;  // 全部落ち着いた（動かさなくてよい）
};
// now[p]：かたまり p の今の t（かたまりごとでなければ1つ）。gone[p]：退場の先端の t（S16。空なら退場なし）。先端が来たら逆の動きで消える
void pose_shards(const ShardMap& map, const std::vector<double>& now, const std::vector<double>& gone, const ShardPose& pose, ShardFrame& out);

} // namespace af2
