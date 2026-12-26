// core の単体テスト（外部ライブラリなし）
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "core/float_pack.h"
#include "core/grains.h"
#include "core/hash.h"
#include "core/arrival.h"
#include "core/char_order.h"
#include "core/color_channel.h"
#include "core/color_parts.h"
#include "core/digest.h"
#include "core/bridge.h"
#include "core/distance.h"
#include "core/ease.h"
#include "core/exit_time.h"
#include "core/fill.h"
#include "core/fill_plan.h"
#include "core/fmm.h"
#include "core/half.h"
#include "core/margin.h"
#include "core/noise.h"
#include "core/parallel.h"
#include "core/parts.h"
#include "core/pipeline.h"
#include "core/loop_time.h"
#include "core/progress_timeline.h"
#include "core/resample.h"
#include "core/seeds.h"
#include "core/shards.h"
#include "core/speed_map.h"
#include "core/speed_table.h"
#include "core/strokes.h"
#include "core/tiles.h"
#include "core/trail.h"

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                              \
	do {                                                                         \
		g_checks++;                                                              \
		if (!(cond)) {                                                           \
			g_failures++;                                                        \
			std::printf("  NG %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                        \
	} while (0)

struct TestCase {
	const char* name;
	std::function<void()> fn;
};

std::vector<TestCase>& registry() {
	static std::vector<TestCase> r;
	return r;
}

struct Register {
	Register(const char* name, std::function<void()> fn) { registry().push_back({ name, std::move(fn) }); }
};

#define TEST(name)                                     \
	static void name();                                \
	static Register reg_##name(#name, name);           \
	static void name()

uint32_t bits_of(float f) {
	uint32_t b;
	std::memcpy(&b, &f, sizeof(b));
	return b;
}

} // namespace

TEST(float_pack_roundtrip_is_bit_exact) {
	std::vector<float> values = { 0.0f, -0.0f, 1.0f, 0.5f, 1e-3f, 3.14159265f, 1000.25f, 65504.0f, 1e6f, 123456.789f,
								  std::numeric_limits<float>::infinity(), std::numeric_limits<float>::max(),
								  std::numeric_limits<float>::denorm_min(), -42.0f };
	uint32_t x = 12345;
	for (int i = 0; i < 1000; i++) {
		x = x * 1664525u + 1013904223u;
		float f;
		std::memcpy(&f, &x, sizeof(f));
		if (!std::isnan(f)) values.push_back(f);
	}
	for (float v : values) {
		CHECK(bits_of(af2::unpack_float(af2::pack_float(v))) == bits_of(v));
	}
	// バイト順：r が最下位バイト
	auto p = af2::pack_float(1.0f);	 // 0x3f800000
	CHECK(p.r == 0x00 && p.g == 0x00 && p.b == 0x80 && p.a == 0x3f);
}

TEST(hash_is_stable_and_sensitive) {
	const char a[] = "AutoFill2";
	const char b[] = "AutoFill3";
	CHECK(af2::hash_bytes(a, sizeof(a)) == af2::hash_bytes(a, sizeof(a)));
	CHECK(af2::hash_bytes(a, sizeof(a)) != af2::hash_bytes(b, sizeof(b)));
	CHECK(af2::hash_bytes(a, sizeof(a), 1) != af2::hash_bytes(a, sizeof(a), 2));
	// 長さだけ違うものも区別する
	std::vector<unsigned char> z1(16, 0), z2(17, 0);
	CHECK(af2::hash_bytes(z1.data(), z1.size()) != af2::hash_bytes(z2.data(), z2.size()));
	// 分けて足しても、続けて足しても同じ値（8バイト単位で分けたとき）
	af2::Hasher h1, h2;
	std::vector<unsigned char> data(64);
	for (size_t i = 0; i < data.size(); i++) data[i] = static_cast<unsigned char>(i * 7);
	h1.add_bytes(data.data(), 64);
	h2.add_bytes(data.data(), 32);
	h2.add_bytes(data.data() + 32, 32);
	CHECK(h1.value() == h2.value());
	// 1ビットの違いでも変わる
	auto d2 = data;
	d2[40] ^= 1;
	CHECK(af2::hash_bytes(data.data(), data.size()) != af2::hash_bytes(d2.data(), d2.size()));
}

TEST(margin_uses_widest_fill) {
	af2::FillMargin fills[3] = {};
	CHECK(af2::compute_margin(fills, 3, 0.0, false) == 0);
	fills[0].grow = 4.2;
	fills[1].blur = 3.0;
	fills[1].displace = 2.0;
	CHECK(af2::compute_margin(fills, 3, 0.0, false) == 5);
	CHECK(af2::compute_margin(fills, 1, 0.0, false) == 5);	// 4.2 → 切り上げ
	CHECK(af2::compute_margin(fills, 3, 1.5, false) == 7);	// 5 + 1.5 → 6.5 → 7
	// 縮小は余白に効かない
	af2::FillMargin shrink[1] = { { -20.0, 0.0, 0.0 } };
	CHECK(af2::compute_margin(shrink, 1, 0.0, false) == 0);
	// フィルタオブジェクトは常に0
	CHECK(af2::compute_margin(fills, 3, 10.0, true) == 0);
	// 上限
	af2::FillMargin huge[1] = { { 1e9, 0.0, 0.0 } };
	CHECK(af2::compute_margin(huge, 1, 0.0, false) == af2::kMaxMargin);
	// NaN は0
	af2::FillMargin nan[1] = { { std::nan(""), 0.0, 0.0 } };
	CHECK(af2::compute_margin(nan, 1, 0.0, false) == 0);
}


//----------------------------------------------------------------------
// S1：到達時間

// 一様な F=1 で、点から測った T が距離に近いか（円がひし形にならない）
TEST(fmm_circle_is_round) {
	const int n = 401;
	af2::ImageF speed(n, n, 1.0f), t;
	std::vector<af2::Source> src{ { 200.5, 200.5, 0.0, 0.0 } };
	auto st = af2::fast_marching(speed, src, t);
	CHECK(st.known == n * n);
	double worst = 0.0, worst_rel = 0.0;
	for (int y = 0; y < n; y++) {
		for (int x = 0; x < n; x++) {
			const double d = std::hypot(x + 0.5 - 200.5, y + 0.5 - 200.5);
			const double e = std::fabs(t.at(x, y) - d);
			worst = std::max(worst, e);
			if (d > 50) worst_rel = std::max(worst_rel, e / d);
		}
	}
	std::printf("  円：最大の誤差 %.3f px、半径50より外の相対誤差 %.3f%%\n", worst, worst_rel * 100);
	CHECK(worst < 0.5);		  // どこでも 0.5px 未満
	CHECK(worst_rel < 0.01);  // 1%未満（ひし形なら対角で約41%ずれる）
	// 対角と軸で同じ距離の所の差
	const double axis = t.at(200 + 141, 200), diag = t.at(200 + 100, 200 + 100);
	CHECK(std::fabs(axis - diag) < 1.5);
}

// 半径と t0：半径の中は t0、外は t0 + (距離 - 半径)/F
TEST(fmm_radius_delay_speed) {
	const int n = 201;
	af2::ImageF speed(n, n, 0.5f), t;
	std::vector<af2::Source> src{ { 100.5, 100.5, 10.0, 3.0 } };
	af2::fast_marching(speed, src, t);
	CHECK(std::fabs(t.at(100, 100) - 3.0f) < 1e-5f);
	CHECK(std::fabs(t.at(105, 100) - 3.0f) < 1e-5f);
	const double expect = 3.0 + (80.0 - 10.0) / 0.5;
	CHECK(std::fabs(t.at(180, 100) - expect) < 2.0);
}

// F=0 の所には届かない。壁の穴を回り込む
TEST(fmm_wall_and_gap) {
	const int n = 100;
	af2::ImageF speed(n, n, 1.0f), t;
	for (int y = 0; y < n; y++)
		if (y < 80) speed.at(50, y) = 0.0f;	 // x=50 の壁、下20pxだけ開いている
	std::vector<af2::Source> src{ { 25.5, 10.5, 0.0, 0.0 } };
	auto st = af2::fast_marching(speed, src, t);
	CHECK(t.at(50, 10) == af2::kNever);
	CHECK(st.known == n * n - 80);
	// 壁の向こう(75,10)は、穴(50,80)を回る：おおよそ 距離(25,10→50,80) + 距離(50,80→75,10)
	const double around = std::hypot(25.0, 70.0) * 2.0;
	CHECK(t.at(75, 10) > around * 0.98);
	CHECK(t.at(75, 10) < around * 1.05);
}

// 透明な所の始点は、近い不透明な所へ動く
TEST(snap_to_opaque_moves_to_nearest) {
	af2::ImageF a(50, 50, 0.0f);
	for (int y = 20; y < 30; y++)
		for (int x = 40; x < 45; x++) a.at(x, y) = 1.0f;
	double x = 10.5, y = 25.5;
	CHECK(af2::snap_to_opaque(a, x, y));
	CHECK(std::fabs(x - 40.5) < 1e-9 && std::fabs(y - 25.5) < 1e-9);
	double x2 = 42.5, y2 = 22.5;
	CHECK(!af2::snap_to_opaque(a, x2, y2));
	af2::ImageF empty(10, 10, 0.0f);
	double x3 = 1, y3 = 1;
	CHECK(!af2::snap_to_opaque(empty, x3, y3));
}

TEST(speed_from_alpha_formula) {
	af2::ImageF a(3, 1, 0.0f), f;
	a.pixels = { 0.0f, 0.5f, 1.0f };
	af2::speed_from_alpha(a, 1.0, f);
	CHECK(f.pixels[0] == 0.0f && f.pixels[1] == 0.5f && f.pixels[2] == 1.0f);
	af2::speed_from_alpha(a, 0.0, f);
	CHECK(f.pixels[0] == 1.0f && f.pixels[1] == 1.0f);
	af2::speed_from_alpha(a, 0.75, f);
	CHECK(std::fabs(f.pixels[0] - 0.25f) < 1e-6f && std::fabs(f.pixels[1] - 0.625f) < 1e-6f);
}

// half の変換：half で表せる値は往復で一致、丸めは最近接
TEST(half_roundtrip) {
	for (uint32_t h = 0; h < 0x7c00u; h++) {
		const float f = af2::half_to_float(static_cast<uint16_t>(h));
		if (af2::float_to_half(f) != h) {
			CHECK(false);
			break;
		}
	}
	CHECK(af2::float_to_half(1.0f) == 0x3c00u);
	CHECK(af2::float_to_half(65504.0f) == 0x7bffu);
	CHECK(af2::float_to_half(1e6f) == 0x7c00u);
	CHECK(af2::half_to_float(af2::float_to_half(1.0f + 1.0f / 4096.0f)) == 1.0f);  // 偶数へ丸め
}

// T を2つの16bitに分けても、32bitに近い精度で戻る
TEST(pack_arrival_precision) {
	const int n = 4096;
	af2::ImageF t(n, 1), f(n, 1, 0.75f);
	uint32_t x = 12345u;
	for (int i = 0; i < n; i++) {
		x = x * 1664525u + 1013904223u;
		t.pixels[i] = static_cast<float>(x % 4000000u) * 0.001f;  // 0〜4000
	}
	t.pixels[7] = af2::kNever;
	af2::PackedArrival p;
	af2::pack_arrival(t, f, p);
	double worst = 0.0;
	for (int i = 0; i < n; i++) {
		const float back = af2::unpack_arrival_t(p, static_cast<size_t>(i));
		if (i == 7) {
			CHECK(back == af2::kNever);
			continue;
		}
		worst = std::max(worst, std::fabs(static_cast<double>(back) - t.pixels[i]));
	}
	std::printf("  Tの詰め方：最大の誤差 %.6f（Tの最大 %.1f）\n", worst, p.scale);
	CHECK(worst < 0.002);  // 4000px で 0.002px 未満
	CHECK(af2::half_to_float(p.data[2]) == 0.75f);
	CHECK(p.data[3] == 0x3c00u);
}

TEST(speed_table_integrates) {
	af2::SpeedTable tb;
	tb.build(std::vector<double>(31, 100.0), 30.0, 1.0);
	CHECK(std::fabs(tb.t_at_frame(30) - 100.0) < 1e-9);
	CHECK(std::fabs(tb.t_at_sec(0.5) - 50.0) < 1e-9);
	CHECK(std::fabs(tb.t_at_frame(60) - 200.0) < 1e-9);	 // 表の外は最後の速度で延ばす
	CHECK(std::fabs(tb.sec_at_t(50.0) - 0.5) < 1e-9);
	// 0→300 に上がる速度（中間点つきの例）：台形の和
	std::vector<double> v(11);
	for (int i = 0; i <= 10; i++) v[i] = i * 30.0;
	tb.build(v, 10.0, 2.0);
	// ∫0..1秒 (300 t) dt ×2 = 300
	CHECK(std::fabs(tb.t_at_frame(10) - 300.0) < 1e-9);
	CHECK(tb.sec_at_t(tb.t_at_frame(4.5)) > 0.449 && tb.sec_at_t(tb.t_at_frame(4.5)) < 0.451);
	// 速度0の間は t が増えない
	tb.build({ 0, 0, 0, 30, 30 }, 30.0, 1.0);
	CHECK(tb.t_at_frame(2) == 0.0);
	CHECK(tb.sec_at_t(0.0) == 0.0);
}


//----------------------------------------------------------------------
// S2：始点

// ピクセルごとの始点：早く始まる方から届く。遅い始点でも、そこまで届くのが遅ければ自分の時刻で始まる
TEST(fmm_initial_image) {
	af2::ImageF speed(100, 1, 1.0f), init(100, 1, af2::kNever), t;
	init.at(10, 0) = 0.0f;
	init.at(90, 0) = 20.0f;
	af2::fast_marching(speed, {}, t, &init);
	CHECK(std::fabs(t.at(10, 0) - 0.0f) < 1e-5f);
	CHECK(std::fabs(t.at(50, 0) - 40.0f) < 1e-3f);	// 左から40
	CHECK(std::fabs(t.at(90, 0) - 20.0f) < 1e-5f);	// 自分の時刻（左からは80）
	CHECK(std::fabs(t.at(70, 0) - 40.0f) < 1e-3f);	// 右の始点から20+20、左からは60
	// 届かない所（F=0）の始点は使わない
	speed.at(90, 0) = 0.0f;
	af2::fast_marching(speed, {}, t, &init);
	CHECK(t.at(90, 0) == af2::kNever);
}

// 遅延の大きい点に、ほかの点から先に届いたら、早い方の時刻になる（穴が残らない）
TEST(fmm_late_point_is_overtaken) {
	af2::ImageF speed(200, 50, 1.0f), t;
	std::vector<af2::Source> src{ { 20.5, 25.5, 4.0, 0.0 }, { 120.5, 25.5, 20.0, 500.0 } };
	af2::fast_marching(speed, src, t);
	CHECK(std::fabs(t.at(120, 25) - 96.0f) < 1.0f);  // 左から 距離100−半径4 で届く（自分の500より早い）
}

TEST(noise_is_seeded_and_spread) {
	af2::FractalNoise a(1), b(1), c(2);
	CHECK(a.fbm(1.3, 2.7, 0.0, 4) == b.fbm(1.3, 2.7, 0.0, 4));
	CHECK(a.fbm(1.3, 2.7, 0.0, 4) != c.fbm(1.3, 2.7, 0.0, 4));
	// 0〜1 への広がり（コントラスト100%）
	std::vector<double> v;
	for (int j = 0; j < 200; j++)
		for (int i = 0; i < 200; i++) v.push_back(a.value01(i * 0.05, j * 0.05, 0.0, 4, 100.0));
	std::sort(v.begin(), v.end());
	const double p5 = v[v.size() * 5 / 100], p95 = v[v.size() * 95 / 100];
	std::printf("  ノイズの広がり：5%%点 %.3f、95%%点 %.3f\n", p5, p95);
	CHECK(p5 < 0.35 && p95 > 0.65);
	// コントラスト0%なら全部0.5
	CHECK(a.value01(3.3, 1.1, 0.0, 4, 0.0) == 0.5);
	// 変化を少し動かすと、値も少しだけ変わる（なめらか）
	CHECK(std::fabs(a.fbm(1.3, 2.7, 0.0, 4) - a.fbm(1.3, 2.7, 0.001, 4)) < 0.01);
}

TEST(noise_seeds_bright_starts_first) {
	af2::NoiseSeedParams p;
	p.duration = 2.0;
	af2::ImageF init, strength;
	const af2::ImageF solid(64, 64, 1.0f);
	af2::noise_seeds(solid, p, [](double sec) { return sec * 100.0; }, init, strength);
	const float top = *std::max_element(strength.pixels.begin(), strength.pixels.end());
	CHECK(*std::min_element(init.pixels.begin(), init.pixels.end()) == 0.0f);  // いちばん明るい所は0秒
	for (size_t i = 0; i < init.pixels.size(); i++) {
		const double expect = (static_cast<double>(top) - strength.pixels[i]) * 2.0 * 100.0;
		if (std::fabs(init.pixels[i] - expect) > 1e-3) {
			CHECK(false);
			break;
		}
	}
	// 位置を動かすと模様が同じだけ動く
	af2::NoiseSeedParams q = p;
	q.offset_x = 5.0;
	af2::ImageF init2, strength2;
	af2::noise_seeds(solid, q, [](double sec) { return sec * 100.0; }, init2, strength2);
	CHECK(std::fabs(strength2.at(20, 10) - strength.at(15, 10)) < 1e-6f);
}

TEST(layer_seeds_center_aligned) {
	af2::ImageF value(20, 20, 0.0f), init, strength;
	value.at(10, 10) = 1.0f;  // レイヤー画像の中心
	af2::layer_seeds(40, 30, value, init, strength);
	CHECK(init.at(20, 15) == 0.0f);	 // こちらの画像の中心
	CHECK(strength.at(20, 15) == 1.0f);
	CHECK(init.at(0, 0) == af2::kNever);
	int count = 0;
	for (float v : init.pixels) count += v == 0.0f;
	CHECK(count == 1);
}

TEST(pack_seed_strength_in_alpha) {
	af2::ImageF t(2, 1, 1.0f), f(2, 1, 1.0f), s(2, 1, 0.0f);
	s.pixels[1] = 1.0f;
	af2::PackedArrival p;
	af2::pack_arrival(t, f, p, &s);
	CHECK(af2::half_to_float(p.data[3]) == 1.0f);
	CHECK(af2::half_to_float(p.data[7]) == 2.0f);
}


//----------------------------------------------------------------------
// S3：速度マップ

TEST(distance_transform_matches_brute_force) {
	const int w = 37, h = 23;
	af2::Image<uint8_t> marked(w, h, 0);
	uint32_t x = 99u;
	for (auto& p : marked.pixels) {
		x = x * 1664525u + 1013904223u;
		p = (x >> 24) < 8;
	}
	af2::ImageF d;
	af2::distance_to_marked(marked, d);
	double worst = 0.0;
	for (int j = 0; j < h; j++) {
		for (int i = 0; i < w; i++) {
			double best = 1e9;
			for (int b = 0; b < h; b++)
				for (int a = 0; a < w; a++)
					if (marked.at(a, b)) best = std::min(best, std::hypot(a - i, b - j));
			worst = std::max(worst, std::fabs(best - d.at(i, j)));
		}
	}
	CHECK(worst < 1e-3);
	// 内側から外までの距離（端も外と見なす）
	af2::Image<uint8_t> inside(9, 9, 1);
	af2::distance_to_outside(inside, d);
	CHECK(std::fabs(d.at(4, 4) - 5.0f) < 1e-4f);
	CHECK(std::fabs(d.at(0, 4) - 1.0f) < 1e-4f);
}

TEST(blur_keeps_constant_and_sum) {
	af2::ImageF a(30, 20, 0.7f);
	af2::blur(a, 6.0);
	CHECK(std::fabs(a.at(0, 0) - 0.7f) < 1e-5f && std::fabs(a.at(15, 10) - 0.7f) < 1e-5f);
	af2::ImageF b(41, 41, 0.0f);
	b.at(20, 20) = 1.0f;
	af2::blur(b, 6.0);
	double sum = 0.0;
	for (float v : b.pixels) sum += v;
	CHECK(std::fabs(sum - 1.0) < 1e-4);
	CHECK(b.at(20, 20) < 0.2f && b.at(20, 20) > b.at(26, 20));
}

TEST(speed_map_formula) {
	af2::ImageF f(3, 1, 1.0f), m(3, 1);
	m.pixels = { 1.0f, 0.0f, 0.5f };
	af2::apply_speed_map(f, m, 100.0);
	CHECK(f.pixels[0] == 1.0f);
	CHECK(std::fabs(f.pixels[1] - std::exp(-1.5f)) < 1e-6f);
	CHECK(std::fabs(f.pixels[2] - std::exp(-0.75f)) < 1e-6f);
	af2::ImageF g(1, 1, 1.0f), z(1, 1, 0.0f);
	af2::apply_speed_map(g, z, -100.0);	// マイナスでは黒い所が速い
	CHECK(g.pixels[0] > 1.0f);
}

TEST(flow_map_lines_follow_depth) {
	// 円の中で、深さに沿って筋が lines 本できる（中心から外へ半径方向に1回は 0→1→0 を繰り返す）
	const int n = 121;
	af2::ImageF alpha(n, n, 0.0f), luma(n, n, 0.0f), out;
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++)
			if (std::hypot(x - 60.0, y - 60.0) <= 50.0) alpha.at(x, y) = 1.0f;
	af2::FlowParams p;
	p.lines = 4;
	af2::flow_map(alpha, luma, p, out);
	int rises = 0;
	float prev = out.at(60, 60);
	for (int x = 59; x >= 10; x--) {
		const float v = out.at(x, 60);
		if (v >= 0.5f && prev < 0.5f) rises++;
		prev = v;
	}
	std::printf("  形に沿う流れ：中心から縁までの筋 %d 本\n", rises);
	CHECK(rises >= 3 && rises <= 5);
	for (float v : out.pixels) {
		if (v < 0.0f || v > 1.0f) {
			CHECK(false);
			break;
		}
	}
	CHECK(out.at(0, 0) == 1.0f);  // 形の外は影響なし
}

TEST(border_slow_is_dark_near_edges) {
	af2::ImageF alpha(80, 80, 0.0f), out;
	for (int y = 10; y < 70; y++)
		for (int x = 10; x < 70; x++) alpha.at(x, y) = 1.0f;
	af2::border_slow_map(alpha, af2::BorderSlowParams{ 6.0, 2.0 }, out);
	CHECK(out.at(40, 40) > 0.99f);
	CHECK(out.at(10, 40) < 0.5f);
	CHECK(out.at(10, 40) < out.at(16, 40));
}

TEST(nearest_marked_matches_brute_force) {
	af2::Image<uint8_t> m(37, 23, 0);
	const int pts[][2] = { { 3, 4 }, { 30, 2 }, { 12, 20 }, { 25, 15 }, { 0, 22 } };
	for (auto& p : pts) m.at(p[0], p[1]) = 1;
	af2::Image<int32_t> n;
	af2::nearest_marked(m, n);
	int bad = 0;
	for (int y = 0; y < m.height; y++) {
		for (int x = 0; x < m.width; x++) {
			int best = 1 << 30;
			for (auto& p : pts) best = std::min(best, (p[0] - x) * (p[0] - x) + (p[1] - y) * (p[1] - y));
			const int32_t k = n.at(x, y);
			const int nx = k % m.width, ny = k / m.width;
			if (k < 0 || !m.at(nx, ny) || (nx - x) * (nx - x) + (ny - y) * (ny - y) != best) bad++;
		}
	}
	CHECK(bad == 0);
	af2::Image<uint8_t> empty(5, 5, 0);
	af2::nearest_marked(empty, n);
	CHECK(n.at(2, 2) == -1);
}

TEST(expand_border_grows_and_shrinks) {
	af2::ImageF a(40, 40, 0.0f);
	for (int y = 15; y < 25; y++)
		for (int x = 15; x < 25; x++) a.at(x, y) = 1.0f;
	af2::ImageF g = a;
	af2::expand_border(g, 3.0);
	CHECK(g.at(12, 20) > 0.99f);	// 3px 外
	CHECK(g.at(11, 20) < 0.01f);	// 4px 外
	af2::ImageF s = a;
	af2::expand_border(s, -3.0);
	CHECK(s.at(17, 20) < 0.01f);	// 内側3px目
	CHECK(s.at(18, 20) > 0.99f);	// 内側4px目
	af2::ImageF z = a;
	af2::expand_border(z, 0.0);
	CHECK(z.pixels == a.pixels);
}

TEST(auto_bridges_connect_all_shapes) {
	// 3つの四角（隙間 6px と 10px）と、遠い四角（隙間 40px）
	af2::ImageF a(200, 60, 0.0f);
	auto box = [&](int x0, int x1) {
		for (int y = 20; y < 40; y++)
			for (int x = x0; x < x1; x++) a.at(x, y) = 1.0f;
	};
	box(10, 30);
	box(36, 56);
	box(66, 86);
	box(126, 146);
	std::vector<af2::Segment> segs;
	auto st = af2::auto_bridges(a, 0.0, segs);
	CHECK(st.components == 4);
	CHECK(st.bridges == 3);
	// 最大距離 20 なら遠い四角にはつながない
	st = af2::auto_bridges(a, 20.0, segs);
	CHECK(st.bridges == 2);
	// 橋を足すと全部つながり、始点1つで全部に届く
	st = af2::auto_bridges(a, 0.0, segs);
	af2::ImageF bridge(a.width, a.height, 0.0f);
	af2::draw_segments(segs, 3.0, bridge);
	af2::ImageF b = a;
	af2::add_bridge(b, bridge);
	af2::ImageF speed, t;
	af2::speed_from_alpha(b, 1.0, speed);
	af2::fast_marching(speed, { af2::Source{ 20.5, 30.5, 0.0, 0.0 } }, t);
	CHECK(t.at(136, 30) != af2::kNever);
	af2::ImageF speed0, t0;
	af2::speed_from_alpha(a, 1.0, speed0);
	af2::fast_marching(speed0, { af2::Source{ 20.5, 30.5, 0.0, 0.0 } }, t0);
	CHECK(t0.at(136, 30) == af2::kNever);
	// 1つだけなら橋なし
	af2::ImageF one(30, 30, 0.0f);
	one.at(5, 5) = 1.0f;
	st = af2::auto_bridges(one, 0.0, segs);
	CHECK(st.components == 1 && segs.empty());
}

TEST(draw_segments_thickness) {
	af2::ImageF b(50, 20, 0.0f);
	af2::draw_segments({ af2::Segment{ 5, 10, 45, 10 } }, 4.0, b);
	CHECK(b.at(25, 9) > 0.99f);	  // 中心 9.5, 距離 0.5
	CHECK(b.at(25, 11) > 0.99f);  // 距離 1.5
	CHECK(b.at(25, 13) < 0.01f);  // 距離 3.5
	CHECK(b.at(25, 0) == 0.0f);
}

TEST(gradient_lut_sorts_and_interpolates) {
	std::vector<float> lut;
	// 位置の逆順に渡しても並べ直す
	af2::build_gradient_lut({ { 1.0f, 0, 0, 1, 1 }, { 0.0f, 1, 0, 0, 1 } }, 5, lut);
	CHECK(std::abs(lut[0] - 1.0f) < 1e-6f && std::abs(lut[2]) < 1e-6f);	 // 先頭は赤
	CHECK(std::abs(lut[4 * 4 + 2] - 1.0f) < 1e-6f);						 // 最後は青
	CHECK(std::abs(lut[2 * 4 + 0] - 0.5f) < 1e-6f && std::abs(lut[2 * 4 + 2] - 0.5f) < 1e-6f);
	// 位置が全部同じなら等間隔
	af2::build_gradient_lut({ { 0.0f, 0, 0, 0, 1 }, { 0.0f, 1, 1, 1, 1 } }, 3, lut);
	CHECK(std::abs(lut[1 * 4] - 0.5f) < 1e-6f);
	// 端より外は端の色
	af2::build_gradient_lut({ { 0.3f, 1, 0, 0, 1 }, { 0.6f, 0, 1, 0, 0.5f } }, 11, lut);
	CHECK(lut[0] == 1.0f && lut[10 * 4 + 1] == 1.0f && lut[10 * 4 + 3] == 0.5f);
	// 色が無ければ白
	af2::build_gradient_lut({}, 4, lut);
	CHECK(lut[0] == 1.0f && lut[3] == 1.0f);
}

TEST(gradient_color_spaces) {
	using af2::ColorSpace;
	const float red[3] = { 1, 0, 0 }, blue[3] = { 0, 0, 1 }, white[3] = { 1, 1, 1 }, green[3] = { 0, 1, 0 };
	float c[3];
	for (int s = 0; s < 6; s++) {
		const auto space = static_cast<ColorSpace>(s);
		// 端は元の色のまま、間は0〜1に収まり、急に変わらない（近い色どうし）
		af2::mix_color(space, red, blue, 0.0f, c);
		CHECK(c[0] == 1.0f && c[1] == 0.0f && c[2] == 0.0f);
		af2::mix_color(space, red, blue, 1.0f, c);
		CHECK(c[0] == 0.0f && c[1] == 0.0f && c[2] == 1.0f);
		float before[3] = { 1, 0, 0 };
		for (int i = 1; i <= 400; i++) {
			af2::mix_color(space, red, blue, i / 400.0f, c);
			for (int j = 0; j < 3; j++) {
				CHECK(c[j] >= 0.0f && c[j] <= 1.0f && std::abs(c[j] - before[j]) < 0.06f);
				before[j] = c[j];
			}
		}
		// 同じ色を混ぜても変わらない。白から色へは、余計な色が付かない
		const float some[3] = { 0.2f, 0.6f, 0.9f };
		af2::mix_color(space, some, some, 0.4f, c);
		for (int j = 0; j < 3; j++) CHECK(std::abs(c[j] - some[j]) < 2e-3f);
		af2::mix_color(space, white, red, 0.5f, c);
		CHECK(c[0] > 0.95f && std::abs(c[1] - c[2]) < 0.2f);
	}
	af2::mix_color(ColorSpace::Linear, red, blue, 0.5f, c);
	CHECK(std::abs(c[0] - 0.7354f) < 1e-3f && c[1] == 0.0f);
	// HSV：赤 → 青は紫を通る。遠回りは緑を通る
	af2::mix_color(ColorSpace::Hsv, red, blue, 0.5f, c);
	CHECK(c[0] > 0.99f && c[1] < 0.01f && c[2] > 0.99f);
	af2::mix_color(ColorSpace::HsvLong, red, blue, 0.5f, c);
	CHECK(c[0] < 0.01f && c[1] > 0.99f && c[2] < 0.01f);
	// OKLab：赤 → 緑の真ん中（別の実装の値と比べる）
	af2::mix_color(ColorSpace::OkLab, red, green, 0.5f, c);
	CHECK(std::abs(c[0] - 0.8163f) < 1e-3f && std::abs(c[1] - 0.6604f) < 1e-3f);
}

TEST(sec_table_inverts_speed) {
	af2::SpeedTable table;
	table.build_constant(200.0, 30.0, 1.0, 400);
	af2::SecTable sec;
	af2::build_sec_table([&](double t) { return table.sec_at_t(t); }, 1000.0f, 1024, sec);
	CHECK(std::abs(af2::sec_lookup(sec, 0.0f)) < 1e-4f);
	CHECK(std::abs(af2::sec_lookup(sec, 500.0f) - 2.5f) < 1e-3f);
	CHECK(std::abs(af2::sec_lookup(sec, 1000.0f) - 5.0f) < 1e-3f);
	// 16bit2つに分けても戻る
	float worst = 0.0f;
	for (float v : sec.sec) {
		uint16_t hi, lo;
		af2::split_half(v / sec.sec_scale, hi, lo);
		const float back = (af2::half_to_float(hi) + af2::half_to_float(lo) / af2::kLoScale) * sec.sec_scale;
		worst = std::max(worst, std::abs(back - v));
	}
	std::printf("  秒の表の誤差の最大 %.6f 秒\n", worst);
	CHECK(worst < 1e-4f);
}

TEST(gradient_mapping_and_cover) {
	using af2::Mapping;
	// 軌跡：塗られたばかりは0、持続時間たつと1
	CHECK(af2::gradient_u(Mapping::Trail, 2.0f, 2.0f, 0, 0, 0, 1.0f) == 0.0f);
	CHECK(std::abs(af2::gradient_u(Mapping::Trail, 2.5f, 2.0f, 0, 0, 0, 1.0f) - 0.5f) < 1e-6f);
	CHECK(af2::gradient_u(Mapping::Trail, 9.0f, 2.0f, 0, 0, 0, 1.0f) == 1.0f);
	// 到達順：塗られた秒 ÷ 持続時間
	CHECK(std::abs(af2::gradient_u(Mapping::Order, 9.0f, 1.0f, 0, 0, 0, 4.0f) - 0.25f) < 1e-6f);
	// フィット：先端0、いちばん早い所1
	CHECK(af2::gradient_u(Mapping::Fit, 0, 0, 100.0f, 100.0f, 0.0f, 1.0f) == 0.0f);
	CHECK(af2::gradient_u(Mapping::Fit, 0, 0, 100.0f, 0.0f, 0.0f, 1.0f) == 1.0f);
	CHECK(std::abs(af2::gradient_u(Mapping::Fit, 0, 0, 100.0f, 60.0f, 20.0f, 1.0f) - 0.5f) < 1e-6f);
	// 先端
	CHECK(af2::front_cover(10.0f, 10.0f, 1.0f, true, 0.0f) == 0.5f);
	CHECK(af2::front_cover(10.0f, 10.5f, 1.0f, false, 0.0f) == 0.0f);
	CHECK(af2::front_cover(10.0f, 9.5f, 1.0f, false, 0.0f) == 1.0f);
	CHECK(std::abs(af2::front_cover(10.0f, 5.0f, 1.0f, true, 20.0f) - 0.75f) < 1e-6f);  // 縁のぼかし20pxで5px内側
}

TEST(bands_start_end_repeat) {
	// t = 秒 × 100
	auto t_of = [](double sec) { return sec * 100.0; };
	// 開始0・終了なし：今までに塗られた所全部
	auto b = af2::make_bands(2.0, 0.0, 0.0, 1, 1.0, t_of);
	CHECK(b.size() == 1 && std::abs(b[0].t_start - 200.0f) < 1e-3f && b[0].t_end < -1e29f);
	CHECK(af2::band_cover(100.0f, 1.0f, 0.0f, b, false, 0.0f) == 1.0f);
	CHECK(af2::band_cover(250.0f, 1.0f, 0.0f, b, false, 0.0f) == 0.0f);
	// 開始50%・終了100%・持続時間1秒：塗られて0.5〜1秒の所（t = 100〜150）
	b = af2::make_bands(2.0, 50.0, 100.0, 1, 1.0, t_of);
	CHECK(af2::band_cover(120.0f, 1.0f, 0.0f, b, false, 0.0f) == 1.0f);
	CHECK(af2::band_cover(160.0f, 1.0f, 0.0f, b, false, 0.0f) == 0.0f);
	CHECK(af2::band_cover(90.0f, 1.0f, 0.0f, b, false, 0.0f) == 0.0f);
	// 拡大10px：帯の両側が10px広がる
	CHECK(af2::band_cover(158.0f, 1.0f, 10.0f, b, false, 0.0f) == 1.0f);
	CHECK(af2::band_cover(92.0f, 1.0f, 10.0f, b, false, 0.0f) == 1.0f);
	CHECK(af2::band_cover(120.0f, 1.0f, -30.0f, b, false, 0.0f) == 0.0f);	// 縮小で幅50pxの帯が消える
	// 繰り返し3：1秒ずつ遅れた帯がもう2本
	b = af2::make_bands(3.0, 0.0, 30.0, 3, 1.0, t_of);
	CHECK(b.size() == 3);
	CHECK(af2::band_cover(285.0f, 1.0f, 0.0f, b, false, 0.0f) == 1.0f);  // 1本目（270〜300）
	CHECK(af2::band_cover(185.0f, 1.0f, 0.0f, b, false, 0.0f) == 1.0f);  // 2本目（170〜200）
	CHECK(af2::band_cover(150.0f, 1.0f, 0.0f, b, false, 0.0f) == 0.0f);  // 帯の間
}

// 進行度の時間表：イージングした進行度を、遅れた塗りやオブジェクト毎の遅延にもそのまま使う
TEST(progress_timeline_follows_easing) {
	// 30fps・3秒。0〜2秒でイーズイン（p = 100 × (秒/2)^2）、その後100%のまま
	std::vector<double> p;
	for (int f = 0; f <= 90; f++) {
		const double sec = f / 30.0;
		p.push_back(sec < 2.0 ? 100.0 * (sec / 2.0) * (sec / 2.0) : 100.0);
	}
	af2::ProgressTimeline tl;
	tl.build(p, 30.0);
	CHECK(tl.animated());
	CHECK(std::abs(tl.progress_at(1.0) - 25.0) < 1e-9);
	CHECK(tl.progress_at(-0.5) == 0.0);	// 始まる前は0
	CHECK(tl.progress_at(10.0) == 100.0);  // 最後より後は最後の値
	// t：100%未満は割合、100%以上は全部埋める
	CHECK(std::abs(tl.t_at(1.0, 400.0) - 100.0) < 1e-9);
	CHECK(tl.t_at(2.5, 400.0) == af2::ProgressTimeline::kFull);
	// 逆：t = 100（25%）に届いたのは1秒
	CHECK(std::abs(tl.sec_reaching(100.0, 400.0) - 1.0) < 1e-3);
	CHECK(tl.sec_reaching(0.0, 400.0) == 0.0);
	// 塗り2（0.5秒遅れ）：今が2.5秒なら、2.0秒の進行度 = 100% → 最後まで届く
	auto t_of = [&](double sec) { return tl.t_at(sec, 400.0); };
	auto b = af2::make_bands(2.5, 50.0, 0.0, 1, 1.0, t_of);
	CHECK(b[0].t_start == static_cast<float>(af2::ProgressTimeline::kFull));
	// 今が1.5秒なら、1.0秒の進行度（25%）＝同じイージングで遅れる
	b = af2::make_bands(1.5, 50.0, 0.0, 1, 1.0, t_of);
	CHECK(std::abs(b[0].t_start - 100.0f) < 1e-3f);
	// まだ始まっていない帯は空（始点に点が出ない）
	b = af2::make_bands(0.3, 50.0, 0.0, 1, 1.0, t_of);
	CHECK(b[0].t_start < -1e29f);
	CHECK(af2::band_cover(0.0f, 1.0f, 0.0f, b, true, 0.0f) == 0.0f);
	// 動かない進行度は animated() = false（前の動きに戻す）
	af2::ProgressTimeline flat;
	flat.build(std::vector<double>(10, 50.0), 30.0);
	CHECK(!flat.animated());
	// 戻る動き（オーバーシュート）でも逆引きは初めて届いた秒
	af2::ProgressTimeline over;
	over.build({ 0.0, 60.0, 40.0, 80.0 }, 1.0);
	CHECK(std::abs(over.sec_reaching(50.0 * 4.0, 400.0) - 50.0 / 60.0) < 1e-9);	// 50% は 0〜1秒の間（0 → 60）
	CHECK(std::abs(over.sec_reaching(70.0 * 4.0, 400.0) - 2.5) < 1e-9);	   // 70% は 2〜3秒の間（60 → 80）
}

// S9：文字の順番
TEST(char_order_ranks) {
	using af2::CharOrder;
	CHECK(af2::char_rank(0, 5, CharOrder::Forward, 0) == 0.0 && af2::char_rank(4, 5, CharOrder::Forward, 0) == 4.0);
	CHECK(af2::char_rank(0, 5, CharOrder::Backward, 0) == 4.0 && af2::char_rank(4, 5, CharOrder::Backward, 0) == 0.0);
	// 中央から：5文字なら 2,1,0,1,2。4文字なら 1,0,0,1（真ん中の2文字が同時）
	CHECK(af2::char_rank(2, 5, CharOrder::FromCenter, 0) == 0.0 && af2::char_rank(0, 5, CharOrder::FromCenter, 0) == 2.0);
	CHECK(af2::char_rank(1, 4, CharOrder::FromCenter, 0) == 0.0 && af2::char_rank(2, 4, CharOrder::FromCenter, 0) == 0.0);
	CHECK(af2::char_rank(0, 4, CharOrder::FromCenter, 0) == 1.0);
	// 外側から：両端が0
	CHECK(af2::char_rank(0, 5, CharOrder::FromOutside, 0) == 0.0 && af2::char_rank(4, 5, CharOrder::FromOutside, 0) == 0.0);
	CHECK(af2::char_rank(2, 5, CharOrder::FromOutside, 0) == 2.0);
	// ランダム：0〜n−1 の並べ替えで、同じシードなら同じ、違うシードなら（たいてい）違う
	std::vector<int> seen(10, 0);
	bool differs = false;
	for (int i = 0; i < 10; i++) {
		const double r = af2::char_rank(i, 10, CharOrder::Random, 7);
		CHECK(r == af2::char_rank(i, 10, CharOrder::Random, 7));
		seen[static_cast<size_t>(r)]++;
		if (r != af2::char_rank(i, 10, CharOrder::Random, 8)) differs = true;
	}
	for (int v : seen) CHECK(v == 1);
	CHECK(differs);
	CHECK(af2::char_rank(0, 1, CharOrder::Random, 3) == 0.0);
}

// S9：色の値
TEST(color_channel_values) {
	using af2::ColorChannel;
	CHECK(af2::channel_value(255, 0, 0, 255, ColorChannel::Red, false) == 1.0f);
	CHECK(af2::channel_value(255, 0, 0, 255, ColorChannel::Green, false) == 0.0f);
	CHECK(std::abs(af2::channel_value(255, 255, 255, 128, ColorChannel::Luma, true) - 128.0f / 255.0f) < 1e-4f);
	CHECK(af2::channel_value(255, 0, 0, 255, ColorChannel::Saturation, false) == 1.0f);
	CHECK(af2::channel_value(200, 200, 200, 255, ColorChannel::Saturation, false) == 0.0f);
	CHECK(af2::channel_value(10, 20, 30, 77, ColorChannel::Alpha, false) == 77.0f / 255.0f);
}

// S9：明るさ始点と辺始点
TEST(value_and_edge_seeds) {
	// 明るさ：明るい所ほど早い。暗い所からなら逆
	af2::ImageF v(3, 1, 0.0f);
	v.pixels = { 1.0f, 0.5f, 0.0f };
	af2::ImageF init, st;
	auto t_of = [](double sec) { return sec * 100.0; };
	const af2::ImageF solid(v.width, v.height, 1.0f);
	af2::value_seeds(v, solid, 2.0, 100.0, false, t_of, init, st);
	CHECK(init.pixels[0] == 0.0f && std::abs(init.pixels[1] - 100.0f) < 1e-3f && std::abs(init.pixels[2] - 200.0f) < 1e-3f);
	af2::value_seeds(v, solid, 2.0, 100.0, true, t_of, init, st);
	CHECK(init.pixels[2] == 0.0f && std::abs(init.pixels[0] - 200.0f) < 1e-3f);
	// いちばん明るい所が 0.5 でも、そこが0秒。透明な所は始点にしない
	af2::ImageF gap = solid;
	gap.pixels[0] = 0.0f;
	af2::value_seeds(v, gap, 2.0, 100.0, false, t_of, init, st);
	CHECK(init.pixels[0] == af2::kNever && init.pixels[1] == 0.0f && std::abs(init.pixels[2] - 100.0f) < 1e-3f);
	// 辺・一方向（左から）：かたまり2つ（x 2〜4 と x 10〜12）。左のかたまりは0、右は線が届いたとき（8px後）
	af2::ImageF a(16, 4, 0.0f);
	for (int y = 0; y < 4; y++) {
		for (int x = 2; x <= 4; x++) a.at(x, y) = 1.0f;
		for (int x = 10; x <= 12; x++) a.at(x, y) = 1.0f;
	}
	af2::edge_seeds(a, af2::EdgeMode::Direction, 0.0, init, st);
	CHECK(init.at(2, 1) == 0.0f);
	CHECK(std::abs(init.at(10, 1) - 8.0f) < 1e-4f);
	CHECK(std::abs(init.at(3, 1) - 1.0f) < 1e-4f);	// 帯の2列目は1px後
	CHECK(init.at(4, 1) == af2::kNever);  // かたまりの奥（2px先）は始点ではない
	CHECK(init.at(6, 1) == af2::kNever);  // 透明な所
	// 右から（180°）：右のかたまりの右端が0
	af2::edge_seeds(a, af2::EdgeMode::Direction, 180.0, init, st);
	CHECK(init.at(12, 1) == 0.0f && std::abs(init.at(4, 1) - 8.0f) < 1e-4f);
	// 外周：縁だけが始点
	af2::ImageF sq(8, 8, 0.0f);
	for (int y = 1; y < 7; y++)
		for (int x = 1; x < 7; x++) sq.at(x, y) = 1.0f;
	af2::edge_seeds(sq, af2::EdgeMode::Outline, 0.0, init, st);
	CHECK(init.at(1, 3) == 0.0f && init.at(3, 1) == 0.0f && init.at(3, 3) == af2::kNever && init.at(0, 0) == af2::kNever);
}

// S9：線画の線を境界に
TEST(line_walls_block_and_fill) {
	// 20×10 の白い板の真ん中に縦の黒い線（x = 10）。左から始めると、線で止まり、線は左が埋まったあとに埋まる
	const int w = 20, h = 10;
	af2::ImageF alpha(w, h, 1.0f), luma(w, h, 1.0f);
	for (int y = 0; y < h; y++) luma.at(10, y) = 0.0f;
	af2::ImageF wall = af2::line_walls(alpha, luma, true, 0.5);
	CHECK(wall.at(10, 3) == 1.0f && wall.at(9, 3) == 0.0f);
	af2::ArrivalInput in;
	in.alpha = alpha;
	in.border = 1.0;
	in.bridge_auto = false;
	in.need_geom = false;
	in.wall = wall;
	in.sec_to_t = [](double s) { return s; };
	in.points.push_back(af2::Source{ 2.5, 5.5, 1.0, 0.0 });
	af2::ArrivalField field;
	af2::ArrivalOutput out;
	af2::compute_arrival(in, field, out, 1);
	const float t_left = af2::unpack_arrival_t(out.packed, static_cast<size_t>(5 * w + 8));
	const float t_line = af2::unpack_arrival_t(out.packed, static_cast<size_t>(5 * w + 10));
	const float t_right = af2::unpack_arrival_t(out.packed, static_cast<size_t>(5 * w + 13));
	CHECK(t_left != af2::kNever && t_line != af2::kNever);
	CHECK(t_line > t_left && t_line < t_left + 3.0f);
	CHECK(t_right == af2::kNever);	// 線の向こうへは行かない（橋なし・境界100%）
	// 点だけ動かすときは field を使い回す。入力に線が無くても、field に残った線で同じように埋まる
	af2::ArrivalInput moved = in;
	moved.wall = af2::ImageF();
	af2::ArrivalOutput out2;
	af2::compute_from_field(moved, field, out2, 1);
	CHECK(af2::unpack_arrival_t(out2.packed, static_cast<size_t>(5 * w + 10)) == t_line);
	// 自動ブリッジがあれば向こうへも届く
	in.bridge_auto = true;
	af2::compute_arrival(in, field, out, 1);
	CHECK(af2::unpack_arrival_t(out.packed, static_cast<size_t>(5 * w + 13)) != af2::kNever);
}

// S9：辺始点と明るさ始点を pipeline に通す（計算解像度1/2でも同じ単位）
TEST(pipeline_edge_and_brightness) {
	const int w = 64, h = 32;
	af2::ImageF alpha(w, h, 1.0f);
	af2::ArrivalInput in;
	in.alpha = alpha;
	in.border = 1.0;
	in.need_geom = false;
	in.sec_to_t = [](double s) { return s * 100.0; };
	in.source = af2::SourceKind::Edge;
	in.edge_angle = 0.0;
	af2::ArrivalField field;
	af2::ArrivalOutput out;
	af2::compute_arrival(in, field, out, 2);
	// 左端から右へ：x = 40 の T は約40
	const float t40 = af2::unpack_arrival_t(out.packed, static_cast<size_t>(16 * w + 40));
	CHECK(std::abs(t40 - 40.0f) < 2.0f);
	in.scale = 0.5;
	af2::compute_arrival(in, field, out, 2);
	std::printf("  辺始点 1/2：x=40 の T %.2f\n", af2::unpack_arrival_t(out.packed, static_cast<size_t>(16 * w + 40)));
	CHECK(std::abs(af2::unpack_arrival_t(out.packed, static_cast<size_t>(16 * w + 40)) - 40.0f) < 3.0f);
	// 明るさ：左が明るい横グラデーション。持続時間1秒（t 100）。右ほど遅く始まる
	in.scale = 1.0;
	in.source = af2::SourceKind::Brightness;
	in.source_value = af2::ImageF(w, h);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) in.source_value.at(x, y) = 1.0f - static_cast<float>(x) / (w - 1);
	in.value_duration = 1.0;
	af2::compute_arrival(in, field, out, 2);
	const float a0 = af2::unpack_arrival_t(out.packed, static_cast<size_t>(16 * w + 0));
	const float a63 = af2::unpack_arrival_t(out.packed, static_cast<size_t>(16 * w + 63));
	CHECK(a0 < 1.0f && a63 > a0 && a63 <= 100.5f);
}

// 個別オブジェクトのパーツの時間がずれていても、今の進行度に合う時刻を表から探す（ちらつきの直し）
TEST(progress_timeline_sec_matching) {
	af2::ProgressTimeline tl;
	tl.build({ 0.0, 0.0, 10.0, 30.0, 60.0, 100.0, 100.0, 100.0 }, 1.0);
	double s = -1.0;
	CHECK(tl.sec_matching(20.0, 0.0, s) && std::abs(s - 2.5) < 1e-9);	   // 10 → 30 の真ん中
	CHECK(tl.sec_matching(30.0, 7.0, s) && std::abs(s - 3.0) < 1e-9);	   // ちょうどフレームの値
	CHECK(tl.sec_matching(100.0, 6.5, s) && std::abs(s - 6.5) < 1e-9);	   // 止まっている所の中ならそのまま
	CHECK(tl.sec_matching(100.0, 2.0, s) && std::abs(s - 5.0) < 1e-9);	   // 止まっている所の端
	CHECK(tl.sec_matching(0.0, 0.7, s) && std::abs(s - 0.7) < 1e-9);
	CHECK(!tl.sec_matching(150.0, 0.0, s));
	// 行って戻る動きでは、近い方
	af2::ProgressTimeline up_down;
	up_down.build({ 0.0, 50.0, 100.0, 50.0, 0.0 }, 1.0);
	CHECK(up_down.sec_matching(50.0, 3.2, s) && std::abs(s - 3.0) < 1e-9);
	CHECK(up_down.sec_matching(50.0, 0.4, s) && std::abs(s - 1.0) < 1e-9);
}

// 並列：スレッドの中の例外は、全部を待ってから呼んだ所へ投げ直す（プロセスが落ちない）
TEST(parallel_for_rethrows) {
	bool caught = false;
	try {
		af2::parallel_for(1000, 4, [](int b, int) {
			if (b > 0) throw std::runtime_error("x");
		});
	} catch (const std::runtime_error&) {
		caught = true;
	}
	CHECK(caught);
	CHECK(af2::threads_for_pixels(110 * 193) == 1);	// 個別オブジェクトのパーツの大きさ
	CHECK(af2::threads_for_pixels(3840LL * 2160) >= 1);
}

// 橋の縁にごく小さい値があっても、見える所の T がつぶれない（花の画像が2フレーム目で全部出た）
TEST(tiny_bridge_cover_keeps_visible_t) {
	const int w = 60, h = 20;
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(w, h, 0.0f);
	in.bridge_layer = af2::ImageF(w, h, 0.0f);
	for (int y = 5; y < 15; y++) {
		for (int x = 5; x < 50; x++) in.alpha.at(x, y) = 1.0f;
		in.bridge_layer.at(50, y) = 2.2e-16f;  // 形のすぐ隣
		in.bridge_layer.at(2, y) = 0.01f;
	}
	in.border = 1.0;
	in.bridge_auto = false;
	in.need_geom = false;
	in.sec_to_t = [](double s) { return s; };
	in.points.push_back(af2::Source{ 5.5, 10.5, 1.0, 0.0 });
	for (double scale : { 1.0, 0.5, 2.0 }) {
		in.scale = scale;
		af2::ArrivalField field;
		af2::ArrivalOutput out;
		af2::compute_arrival(in, field, out, 1);
		CHECK(out.packed.scale < 100.0f);
		const float t = af2::unpack_arrival_t(out.packed, static_cast<size_t>(10 * w + 45));
		CHECK(t > 36.0f && t < 44.0f);
	}
	// 見えない所の大きい T は割る数に入れず、最大に丸める
	af2::ImageF t(3, 1, 0.0f), f(3, 1, 1.0f), vis(3, 1, 1.0f);
	t.pixels = { 10.0f, 100.0f, 1e15f };
	vis.pixels[2] = 0.0f;
	af2::PackedArrival p;
	af2::pack_arrival(t, f, p, nullptr, 1, &vis);
	CHECK(p.scale == 100.0f);
	CHECK(std::abs(af2::unpack_arrival_t(p, 0) - 10.0f) < 0.001f);
	CHECK(af2::unpack_arrival_t(p, 2) == 100.0f);
}

// S10：ループ再生の時刻
TEST(loop_time_repeat_and_pingpong) {
	CHECK(af2::loop_time(3.5, 0, 2.0) == 3.5);
	CHECK(std::abs(af2::loop_time(3.5, 1, 2.0) - 1.5) < 1e-9);
	CHECK(std::abs(af2::loop_time(2.5, 2, 2.0) - 1.5) < 1e-9);	 // 戻り道
	CHECK(std::abs(af2::loop_time(4.5, 2, 2.0) - 0.5) < 1e-9);	 // 2周目の行き
	CHECK(af2::loop_time(-0.3, 1, 2.0) == -0.3);				 // 始まる前はそのまま
}

// S10：先端の網点。平均の被覆率はほぼ c、両端は 0 と 1
TEST(tip_pattern_average) {
	for (int k = 0; k < 3; k++) {
		af2::TipStyle tip;
		tip.width = 20.0f;
		tip.size = 8.0f;
		tip.pattern = static_cast<af2::TipPattern>(k);
		CHECK(af2::tip_pattern_cover(0.0f, 3.0f, 4.0f, tip, true) == 0.0f);
		CHECK(af2::tip_pattern_cover(1.0f, 3.0f, 4.0f, tip, true) == 1.0f);
		for (float c : { 0.25f, 0.5f, 0.75f }) {
			double sum = 0.0;
			const int n = 64;
			for (int y = 0; y < n; y++)
				for (int x = 0; x < n; x++) sum += af2::tip_pattern_cover(c, x + 0.5f, y + 0.5f, tip, true);
			const double avg = sum / (n * n);
			CHECK(std::abs(avg - c) < 0.12);
		}
	}
	// 帯の先端：先端より前は0、幅より後ろは1
	af2::TipStyle tip;
	tip.width = 10.0f;
	std::vector<af2::Band> bands{ af2::Band{ 50.0f, -1e30f } };
	CHECK(af2::band_cover(55.0f, 1.0f, 0.0f, bands, true, 0.0f, &tip, 0.0f, 0.0f) == 0.0f);
	CHECK(af2::band_cover(30.0f, 1.0f, 0.0f, bands, true, 0.0f, &tip, 0.0f, 0.0f) == 1.0f);
}

// S10：輪郭を先に。帯（縁）が先に全部塗られ、中はそのあと
TEST(outline_first_band_then_inside) {
	const int w = 60, h = 40;
	af2::ImageF alpha(w, h, 0.0f);
	for (int y = 5; y < 35; y++)
		for (int x = 5; x < 55; x++) alpha.at(x, y) = 1.0f;
	af2::ArrivalInput in;
	in.alpha = alpha;
	in.border = 1.0;
	in.need_geom = false;
	in.sec_to_t = [](double s) { return s; };
	in.points.push_back(af2::Source{ 30.5, 20.5, 1.0, 0.0 });  // 真ん中の点は、帯の近い所へ動く
	in.outline_first = true;
	in.outline_width = 3.0;
	in.outline_inner = 1.0;
	af2::ArrivalField field;
	af2::ArrivalOutput out;
	af2::compute_arrival(in, field, out, 1);
	auto t_at = [&](int x, int y) { return af2::unpack_arrival_t(out.packed, static_cast<size_t>(y * w + x)); };
	float band_max = 0.0f;
	for (int y = 5; y < 35; y++)
		for (int x = 5; x < 55; x++)
			if (x < 8 || x >= 52 || y < 8 || y >= 32) band_max = std::max(band_max, t_at(x, y));
	CHECK(band_max > 0.0f && band_max < af2::kNever);
	CHECK(t_at(30, 20) > band_max);	 // 中は帯が全部塗られてから
	CHECK(t_at(30, 20) < af2::kNever);
	// 中の開始 0：中は帯のすぐ後ろから始まる（中心は帯の最大より早い）
	in.outline_inner = 0.0;
	af2::compute_arrival(in, field, out, 1);
	CHECK(t_at(30, 20) < band_max);
}

TEST(blend_modes) {
	using af2::Blend;
	const af2::Rgba red{ 1, 0, 0, 1 }, half_blue{ 0, 0, 0.5f, 0.5f }, gray{ 0.5f, 0.5f, 0.5f, 1 }, none{ 0, 0, 0, 0 };
	auto near = [](const af2::Rgba& a, const af2::Rgba& b) {
		return std::abs(a.r - b.r) < 1e-5f && std::abs(a.g - b.g) < 1e-5f && std::abs(a.b - b.b) < 1e-5f && std::abs(a.a - b.a) < 1e-5f;
	};
	CHECK(near(af2::blend(red, half_blue, Blend::Normal, 1), af2::Rgba{ 0.5f, 0, 0.5f, 1 }));
	CHECK(near(af2::blend(none, red, Blend::Normal, 0.5f), af2::Rgba{ 0.5f, 0, 0, 0.5f }));
	CHECK(near(af2::blend(gray, gray, Blend::Mul, 1), af2::Rgba{ 0.25f, 0.25f, 0.25f, 1 }));
	CHECK(near(af2::blend(gray, gray, Blend::Add, 1), af2::Rgba{ 1, 1, 1, 1 }));
	CHECK(near(af2::blend(gray, gray, Blend::Screen, 1), af2::Rgba{ 0.75f, 0.75f, 0.75f, 1 }));
	CHECK(near(af2::blend(red, gray, Blend::Diff, 1), af2::Rgba{ 0.5f, 0.5f, 0.5f, 1 }));
	CHECK(near(af2::blend(red, gray, Blend::Sub, 1), af2::Rgba{ 0.5f, 0, 0, 1 }));
	// 下が透明なら上がそのまま
	CHECK(near(af2::blend(none, gray, Blend::Mul, 1), gray));
	// シルエット：上の形で抜く。ステンシル：上の形の中だけ残す
	CHECK(near(af2::blend(red, half_blue, Blend::Silhouette, 1), af2::Rgba{ 0.5f, 0, 0, 0.5f }));
	CHECK(near(af2::blend(red, half_blue, Blend::Stencil, 1), af2::Rgba{ 0.5f, 0, 0, 0.5f }));
	CHECK(near(af2::blend(red, none, Blend::Stencil, 1), none));
	CHECK(near(af2::blend(red, none, Blend::Stencil, 0), red));
}

TEST(shape_geometry_signed_distance) {
	af2::ImageF a(30, 30, 0.0f);
	for (int y = 10; y < 20; y++)
		for (int x = 10; x < 20; x++) a.at(x, y) = 1.0f;
	af2::ImageF d;
	af2::Image<int16_t> dx, dy;
	af2::shape_geometry(a, d, dx, dy);
	CHECK(std::abs(d.at(5, 15) - 5.0f) < 1e-5f && dx.at(5, 15) == 5 && dy.at(5, 15) == 0);
	CHECK(std::abs(d.at(10, 15) + 1.0f) < 1e-5f);	// 縁の中
	CHECK(std::abs(d.at(14, 15) + 5.0f) < 1e-5f);
	CHECK(dx.at(14, 15) == 0 && dy.at(14, 15) == 0);
	CHECK(std::abs(d.at(25, 25) - std::sqrt(72.0f)) < 1e-4f && dx.at(25, 25) == -6 && dy.at(25, 25) == -6);
	af2::ImageF e(5, 5, 0.0f);
	af2::shape_geometry(e, d, dx, dy);
	CHECK(d.at(2, 2) == af2::kNoShape);
}

// S8：FMM を速くしても、平らな速さの円の T は距離と合う（2次精度）
TEST(fmm_fast_heap_matches_distance) {
	const int n = 201;
	af2::ImageF speed(n, n, 1.0f), t;
	af2::fast_marching(speed, { af2::Source{ 100.5, 100.5, 0.0, 0.0 } }, t);
	double worst = 0.0;
	for (int y = 0; y < n; y += 5)
		for (int x = 0; x < n; x += 5) {
			const double d = std::hypot(x - 100.0, y - 100.0);
			if (d < 20.0) continue;	// 点の近くは斜めの誤差が大きい（前の版と同じ）
			worst = std::max(worst, std::abs(t.at(x, y) - d) / d);
		}
	CHECK(worst < 0.02);
	// 同じ入力なら毎回同じ（候補の並び方で変わらない）
	af2::ImageF t2;
	af2::fast_marching(speed, { af2::Source{ 100.5, 100.5, 0.0, 0.0 } }, t2);
	CHECK(t.pixels == t2.pixels);
}

// S8：確定した所から広げる。確定した所は変わらず、速さ0の所には届かない
TEST(fmm_from_known_region) {
	af2::ImageF speed(40, 20, 1.0f), known(40, 20, af2::kNever), out;
	for (int y = 0; y < 20; y++) known.at(5, y) = 10.0f;	// 縦の線（T=10）
	for (int y = 0; y < 20; y++) speed.at(30, y) = 0.0f;	 // 壁
	af2::fast_marching_from(speed, known, out);
	CHECK(out.at(5, 7) == 10.0f);
	CHECK(std::abs(out.at(15, 7) - 20.0f) < 0.05f);
	CHECK(std::abs(out.at(0, 7) - 15.0f) < 0.05f);
	CHECK(out.at(30, 7) == af2::kNever && out.at(35, 7) == af2::kNever);
}

// S8：形の外へ延ばすのは、形から limit px までの所だけ
TEST(extend_outside_limited) {
	af2::ImageF a(60, 20, 0.0f), t(60, 20, af2::kNever);
	for (int y = 0; y < 20; y++)
		for (int x = 0; x < 10; x++) {
			a.at(x, y) = 1.0f;
			t.at(x, y) = static_cast<float>(x);
		}
	af2::ImageF d, ext;
	af2::Image<int16_t> dx, dy;
	af2::shape_geometry(a, d, dx, dy);
	af2::extend_outside(a, t, ext, &d, 8.0f);
	CHECK(ext.at(3, 5) == 3.0f);
	CHECK(std::abs(ext.at(14, 5) - 14.0f) < 0.1f);	// 形の端（x=9, T=9）から5px
	CHECK(ext.at(30, 5) == af2::kNever);
	af2::ImageF full;
	af2::extend_outside(a, t, full);
	CHECK(std::abs(full.at(30, 5) - 30.0f) < 0.2f);
}

// S8：並列にしても、まとめた前処理の結果は1本のときと同じ
TEST(pipeline_parallel_same_result) {
	const int w = 160, h = 90;
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(w, h, 0.0f);
	af2::draw_segments({ { 20, 20, 60, 30 }, { 80, 25, 85, 70 }, { 110, 60, 140, 40 } }, 8.0, in.alpha);
	in.luma = in.alpha;
	in.border = 1.0;
	in.bridge_auto = true;
	in.bridge_thickness = 3.0;
	in.map_flow = true;
	in.map_border = true;
	in.map_influence = 100.0;
	in.points.push_back(af2::Source{ 40, 25, 0.0, 0.0 });
	in.extend_px = 16.0;
	af2::ArrivalField f1, f4;
	af2::ArrivalOutput one, many;
	af2::compute_arrival(in, f1, one, 1);
	af2::compute_arrival(in, f4, many, 4);
	CHECK(one.packed.data == many.packed.data);
	CHECK(one.geom_half == many.geom_half);
	CHECK(f1.map_half == f4.map_half);
	CHECK(f1.shape_half == f4.shape_half && f1.bridge_half == f4.bridge_half);
	CHECK(one.visible.t_max == many.visible.t_max && one.visible.t_min == many.visible.t_min && one.visible.f_min == many.visible.f_min && one.visible.all_reached == many.visible.all_reached);
	CHECK(f1.bridges.components == 3 && f1.bridges.bridges == 2);
	CHECK(af2::arrival_bytes(one) == static_cast<size_t>(w) * h * (4 + 4) * 2);
	CHECK(af2::field_bytes(f1) == static_cast<size_t>(w) * h * (3 * 4 + 5 * 2));
	// 点だけ動かしたときは、途中の結果を使い回しても全部作り直したときと同じ
	in.points[0] = af2::Source{ 120, 50, 0.0, 0.0 };
	af2::ArrivalField fresh;
	af2::ArrivalOutput full, reuse;
	af2::compute_arrival(in, fresh, full, 4);
	af2::compute_from_field(in, f1, reuse, 4);
	CHECK(full.packed.data == reuse.packed.data && full.geom_half == reuse.geom_half);
	CHECK(full.packed.data != one.packed.data);
	// 拡大縮小を使わないときは形の距離を作らない
	in.need_geom = false;
	in.extend_px = 0.0;
	af2::ArrivalField lean_f;
	af2::ArrivalOutput lean;
	af2::compute_arrival(in, lean_f, lean, 4);
	CHECK(lean.geom_half.empty() && !lean_f.has_geom && lean_f.sd.empty());
	CHECK(lean.packed.data == full.packed.data);
}

// S8：行を分けて動かしても、全部の行を1回ずつ通る
TEST(parallel_for_covers_all) {
	for (int n : { 0, 1, 63, 64, 1000 }) {
		std::vector<int> hit(static_cast<size_t>(n), 0);
		af2::parallel_for(n, 4, [&](int b, int e) {
			for (int i = b; i < e; i++) hit[static_cast<size_t>(i)]++;
		});
		CHECK(std::all_of(hit.begin(), hit.end(), [](int v) { return v == 1; }));
	}
}

// S8：計算解像度の拡大縮小
TEST(resample_image_and_arrival) {
	af2::ImageF a(4, 2, 0.0f);
	for (int y = 0; y < 2; y++)
		for (int x = 0; x < 2; x++) a.at(x, y) = 1.0f;
	af2::ImageF half = af2::resize_image(a, 2, 1);	// 面積の平均
	CHECK(half.width == 2 && half.height == 1 && std::abs(half.at(0, 0) - 1.0f) < 1e-6f && std::abs(half.at(1, 0)) < 1e-6f);
	af2::ImageF big = af2::resize_image(half, 4, 2);  // 直線補間
	CHECK(std::abs(big.at(0, 0) - 1.0f) < 1e-6f && std::abs(big.at(1, 0) - 0.75f) < 1e-6f && std::abs(big.at(3, 1)) < 1e-6f);
	af2::ImageF t(2, 1, af2::kNever);
	t.at(0, 0) = 10.0f;
	af2::ImageF t2 = af2::resize_arrival(t, 4, 1, 2.0f);  // 届かない所は混ぜない。値は2倍
	CHECK(t2.at(0, 0) == 20.0f && t2.at(1, 0) == 20.0f && t2.at(2, 0) == 20.0f && t2.at(3, 0) == af2::kNever);
	CHECK(af2::scaled_size(5, 0.5) == 3 && af2::scaled_size(1, 0.5) == 1 && af2::scaled_size(7, 2.0) == 14);
}

// S8：計算解像度 1/2・2倍でも、T は出力の px でほぼ同じ
TEST(pipeline_scale_keeps_units) {
	const int w = 200, h = 120;
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(w, h, 0.0f);
	af2::draw_segments({ { 20, 60, 180, 60 } }, 30.0, in.alpha);
	in.border = 1.0;
	in.points.push_back(af2::Source{ 25.0, 60.0, 0.0, 5.0 });
	in.need_geom = false;
	af2::ArrivalField f1;
	af2::ArrivalOutput o1;
	af2::compute_arrival(in, f1, o1, 2);
	for (double sc : { 0.5, 2.0 }) {
		in.scale = sc;
		af2::ArrivalField f;
		af2::ArrivalOutput o;
		af2::compute_arrival(in, f, o, 2);
		CHECK(f.scale == sc && f.speed.width == af2::scaled_size(w, sc));
		CHECK(o.packed.data.size() == o1.packed.data.size() && f.shape_half.size() == static_cast<size_t>(w) * h);
		// 線の右端近く（始点から約150px、遅延の t0 = 5）
		const size_t i = static_cast<size_t>(60) * w + 175;
		const float ta = af2::unpack_arrival_t(o1.packed, i), tb = af2::unpack_arrival_t(o.packed, i);
		CHECK(std::abs(ta - 155.0f) < 3.0f);
		CHECK(std::abs(tb - ta) < 3.0f);
		// 縁の薄いピクセル（F が小さい）の T は解像度で少し変わる。4%まで
		CHECK(std::abs(o.visible.t_max - o1.visible.t_max) < 0.04f * o1.visible.t_max);
	}
}

// FMM の待ち行列（T の箱）：T がとても大きく散らばっても、順番どおりに全部届く
TEST(fmm_wide_time_range) {
	// 1列の道。速さが 1 と 1e-6 で交互に変わるので、T が 1 から 1e8 まで飛ぶ
	const int n = 400;
	af2::ImageF f(n, 1, 1.0f), t;
	for (int x = 0; x < n; x++) f.at(x, 0) = x % 4 == 3 ? 1e-6f : 1.0f;
	const auto st = af2::fast_marching(f, { af2::Source{ 0.5, 0.5, 0.0, 0.0 } }, t);
	CHECK(st.known == n);
	double sum = 0.0;
	bool increasing = true;
	for (int x = 1; x < n; x++) {
		increasing = increasing && t.at(x, 0) > t.at(x - 1, 0);
		sum += 1.0 / f.at(x, 0);
	}
	CHECK(increasing);
	CHECK(std::abs(t.at(n - 1, 0) / sum - 1.0) < 0.35);	 // 2次精度なので、速さが急に変わる所では足し算と少しずれる
	// ばらばらの速さ・たくさんの始点・始まる t の差が大きいとき：届いた所は、隣より早い理由がある（始点か、隣より遅い）
	const int w = 90, h = 70;
	af2::ImageF g(w, h), t2, init(w, h, af2::kNever);
	uint32_t r = 12345;
	auto rnd = [&] {
		r = r * 1664525u + 1013904223u;
		return static_cast<double>(r >> 8) / 16777216.0;
	};
	for (auto& v : g.pixels) v = rnd() < 0.2 ? 0.0f : static_cast<float>(std::pow(10.0, -6.0 * rnd()));
	for (auto& v : init.pixels)
		if (rnd() < 0.02) v = static_cast<float>(rnd() * 1e5);
	const auto st2 = af2::fast_marching(g, {}, t2, &init);
	bool ok = true;
	int known = 0;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const float v = t2.at(x, y);
			if (v == af2::kNever) continue;
			known++;
			if (v == init.at(x, y)) continue;
			ok = ok && v < init.at(x, y);
			float m = af2::kNever;
			for (auto [ox, oy] : { std::pair{ 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } })
				if (t2.inside(x + ox, y + oy)) m = std::min(m, t2.at(x + ox, y + oy));
			ok = ok && m <= v;
		}
	CHECK(ok);
	CHECK(known == st2.known && known > 1000);
}

// 形の番号づけ（横の帯でつなぐ）：斜め・コの字・渦でも、つながった形は1つ
TEST(bridge_components) {
	auto count = [](const std::vector<std::string>& rows) {
		af2::ImageF a(static_cast<int>(rows[0].size()), static_cast<int>(rows.size()), 0.0f);
		for (int y = 0; y < a.height; y++)
			for (int x = 0; x < a.width; x++) a.at(x, y) = rows[static_cast<size_t>(y)][static_cast<size_t>(x)] == '#' ? 1.0f : 0.0f;
		std::vector<af2::Segment> segs;
		const auto st = af2::auto_bridges(a, 0.0, segs);
		CHECK(st.components <= 1 || st.bridges == st.components - 1);
		return st.components;
	};
	CHECK(count({ "#...#", ".#.#.", "..#.." }) == 1);
	CHECK(count({ "#.#.#", "#.#.#", "#####" }) == 1);
	CHECK(count({ "#####", "#...#", "#.#.#", "#...#", "#####" }) == 2);
	CHECK(count({ "#######", "......#", "#####.#", "#...#.#", "#.###.#", "#.....#", "#######" }) == 1);
	CHECK(count({ "##..##", "......", "##..##" }) == 4);
	CHECK(count({ "....", "....", "...." }) == 0);
	CHECK(count({ "##.", "..#", "##." }) == 1);
}

TEST(visible_range_and_bands_full) {
	af2::ImageF a(70, 70, 0.0f), t(70, 70, af2::kNever), f(70, 70, 1.0f);
	CHECK(!af2::visible_range(a, t, f).all_reached);
	for (int x = 10; x < 60; x++) {
		a.at(x, 30) = 1.0f;
		t.at(x, 30) = static_cast<float>(x);
	}
	t.at(0, 0) = 1e9f;	// 見えない所は数えない
	f.at(20, 30) = 0.25f;
	for (int threads : { 1, 4 }) {
		const auto r = af2::visible_range(a, t, f, threads);
		CHECK(r.t_min == 10.0f && r.t_max == 59.0f && r.f_min == 0.25f && r.all_reached);
	}
	const auto r = af2::visible_range(a, t, f);
	CHECK(!af2::bands_full({ { 60.0f, -1e30f } }, r, 0.5));
	CHECK(af2::bands_full({ { 63.5f, -1e30f } }, r, 0.5));	 // (63.5 − 59) × 0.25 ≧ 0.5 + 0.5
	CHECK(!af2::bands_full({ { 63.5f, 1.0f } }, r, 0.5));	 // 後ろがある帯は覆わない
	CHECK(af2::bands_full({ { 5.0f, 1.0f }, { 1e30f, -1e30f } }, r, 100.0));
	a.at(5, 5) = 1.0f;	// 届かない所
	CHECK(!af2::visible_range(a, t, f).all_reached);
}

// 描く塗りを減らしても、重ねた結果が変わらない
TEST(plan_fills_cases) {
	auto fill = [](int index, bool full) {
		af2::PlanFill p;
		p.index = index;
		p.opaque = p.started = true;
		p.full = full;
		return p;
	};
	using V = std::vector<int>;
	// 全部を覆う塗りの下は描かない
	CHECK((af2::plan_fills({ fill(0, true), fill(1, true), fill(2, false) }, true).draw == V{ 1, 2 }));
	auto top = fill(1, true);
	for (int k = 0; k < 6; k++) {
		auto p = top;
		if (k == 0) p.opacity = 0.9f;
		if (k == 1) p.opaque = false;
		if (k == 2) p.blend = af2::Blend::Add;
		if (k == 3) p.blur = 3.0;
		if (k == 4) p.grow = -2.0;
		if (k == 5) p.grow = 2.0;  // 縁の薄い画素が拡大の量で薄くなる
		CHECK((af2::plan_fills({ fill(0, true), p }, true).draw == V{ 0, 1 }));
	}
	// 下の塗りが形の外に出るなら残す。形を保つなら隠れる
	auto wide = fill(0, false);
	wide.grow = 5.0;
	CHECK((af2::plan_fills({ wide, top }, true).draw == V{ 0, 1 }));
	wide.keep_shape = true;
	CHECK((af2::plan_fills({ wide, top }, true).draw == V{ 1 }));
	// 届かない所があるとき、色を運ぶ塗り（ぼかし・ディスプレイス）は残す
	auto moved = fill(0, false);
	moved.keep_shape = true;
	moved.displace = 4.0;
	CHECK((af2::plan_fills({ moved, top }, false).draw == V{ 0, 1 }));
	CHECK((af2::plan_fills({ moved, top }, true).draw == V{ 1 }));
	// 始まっていない塗りは描かない。ステンシルは下を消すので残す。下が無いシルエット・ステンシルは描かない
	auto wait = fill(1, false);
	wait.started = false;
	CHECK((af2::plan_fills({ fill(0, false), wait }, true).draw == V{ 0 }));
	wait.blend = af2::Blend::Stencil;
	CHECK((af2::plan_fills({ fill(0, false), wait }, true).draw == V{ 0, 1 }));
	CHECK(af2::plan_fills({ wait }, true).draw.empty());
	// 元画像のまま
	auto src = fill(0, true);
	src.original = true;
	CHECK(af2::plan_fills({ src }, true).source_only);
	CHECK(af2::plan_fills({ fill(1, false), src }, true).source_only);
	CHECK(!af2::plan_fills({ src }, false).source_only);
	CHECK(!af2::plan_fills({ src, fill(1, false) }, true).source_only);
	CHECK(!af2::plan_fills({ fill(0, true) }, true).source_only);
}

// S12：かたまりに分ける
TEST(parts_split_and_rank) {
	af2::ImageF reach(40, 20, 0.0f);
	auto box = [&](int x0, int y0, int x1, int y1) {
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++) reach.at(x, y) = 1.0f;
	};
	box(2, 2, 6, 6);	// 左上 16px
	box(3, 12, 7, 18);	// 左下 24px（中心の x は1px右）
	box(20, 5, 30, 15);	// 真ん中 100px
	box(35, 5, 37, 7);	// 右 4px
	af2::Image<int32_t> part;
	std::vector<af2::Part> parts;
	std::vector<af2::Source> loose;
	for (int threads : { 1, 4 }) {
		af2::split_parts(reach, part, parts, loose, threads);
		CHECK(parts.size() == 4);
	}
	const int a = part.at(3, 3), b = part.at(4, 14), c = part.at(25, 10), d = part.at(35, 5);
	CHECK(a != b && b != c && c != d && a != c);
	CHECK(part.at(0, 0) == a && part.at(39, 19) != a);	// 外はいちばん近いかたまり
	const auto at = [&](int id) { return parts[static_cast<size_t>(id)]; };
	CHECK(at(c).x0 == 20.0 && at(c).x1 == 30.0 && at(c).cx() == 25.0 && at(c).cy() == 10.0 && at(c).area == 100.0);
	using O = af2::PartOrder;
	auto rank = [&](O o, uint32_t seed = 0) { return af2::part_ranks(parts, o, seed, 40.0, 20.0); };
	auto r = rank(O::Left);
	CHECK(r[static_cast<size_t>(a)] == 0.0 && r[static_cast<size_t>(b)] == 0.0);	// 縦に並ぶ物は一緒
	CHECK(r[static_cast<size_t>(c)] == 1.0 && r[static_cast<size_t>(d)] == 2.0);
	r = rank(O::Right);
	CHECK(r[static_cast<size_t>(d)] == 0.0 && r[static_cast<size_t>(a)] == r[static_cast<size_t>(b)]);
	r = rank(O::Large);
	CHECK(r[static_cast<size_t>(c)] == 0.0 && r[static_cast<size_t>(d)] == 3.0);
	r = rank(O::Center);
	CHECK(r[static_cast<size_t>(c)] == 0.0);
	auto q = rank(O::Random, 5);
	CHECK(q == rank(O::Random, 5));
	std::sort(q.begin(), q.end());
	CHECK((q == std::vector<double>{ 0.0, 1.0, 2.0, 3.0 }));
	// 点は、かたまりごとの中心から。中に無ければ近い所へ
	const auto src = af2::part_sources(reach, part, parts, { af2::Source{ 100.0, 0.0, 1.0, 3.0 } });
	CHECK(src.size() == 4);
	for (const auto& p : src) {
		CHECK(part.at(static_cast<int>(p.x), static_cast<int>(p.y)) == p.part && reach.at(static_cast<int>(p.x), static_cast<int>(p.y)) == 1.0f);
		CHECK(p.t0 == 3.0);
	}
	af2::ImageF init(40, 20, af2::kNever);
	init.at(3, 3) = 0.0f;
	CHECK(af2::parts_without_seed(init, part, 4).size() == 3);
	// 形が無い画像
	af2::split_parts(af2::ImageF(8, 8, 0.0f), part, parts, loose);
	CHECK(parts.size() == 1 && part.at(4, 4) == 0);
}

// S12：GPU に送る表と番号
TEST(part_table_round_trip) {
	for (double v : { 0.0, 1.5, -3.25, 1234.567, 0.0001 }) {
		uint16_t p[2];
		af2::put_part_value(p, v, 2000.0);
		CHECK(std::abs(af2::get_part_value(p, 2000.0f) - v) < 2000.0 * 1e-6);
	}
	uint16_t p[2];
	af2::put_part_value(p, 1e30, 10.0);
	CHECK(af2::get_part_value(p, 10.0f) > 1e29f);
	af2::put_part_value(p, -1e30, 10.0);
	CHECK(af2::get_part_value(p, 10.0f) < -1e29f);
	// 番号は、16bit浮動小数のまま送っても1つずつ違う
	for (int id : { 0, 1, 1023, 1024, af2::kMaxParts - 1 }) {
		const float f = af2::half_to_float(af2::part_to_half(id));
		CHECK(f >= 1.0f && f < 65504.0f && af2::float_to_half(f) - 0x3c00 == id);
	}
	std::vector<uint16_t> table;
	std::vector<af2::PartClock> clocks(3);
	clocks[2].t = 12.0;
	clocks[2].sec = 0.5;
	clocks[1].t_max = 90.0;
	af2::build_part_table(clocks, { { { 1.0f, -1e30f }, { 2.0f, 0.5f }, { 3.0f, 1.0f } } }, 100.0, 4.0, table);
	CHECK(table.size() == static_cast<size_t>(3 * (af2::kPartHeadRows + 1) * 4));
	CHECK(std::abs(af2::get_part_value(&table[2 * 4], 4.0f) - 0.5f) < 1e-4f && std::abs(af2::get_part_value(&table[2 * 4 + 2], 100.0f) - 12.0f) < 1e-3f);
	CHECK(std::abs(af2::get_part_value(&table[(3 + 1) * 4 + 2], 100.0f) - 90.0f) < 1e-3f);
	const uint16_t* band = &table[static_cast<size_t>(3 * af2::kPartHeadRows * 4)];
	CHECK(std::abs(af2::get_part_value(band + 4, 100.0f) - 2.0f) < 1e-3f && af2::get_part_value(band + 2, 100.0f) < -1e29f);
}

// S12：進め方「時間」のイージング
TEST(ease_curves) {
	for (auto m : { af2::Ease::Linear, af2::Ease::In, af2::Ease::Out, af2::Ease::InOut }) {
		const auto v = af2::ease_progress(m, 3.0);
		CHECK(v.front() == 0.0 && v.back() == 100.0 && static_cast<int>(v.size()) == af2::kEaseSamples + 1);
		CHECK(std::is_sorted(v.begin(), v.end()));
	}
	CHECK(std::abs(af2::ease(0.5, af2::Ease::In, 2.0) - 0.25) < 1e-12 && std::abs(af2::ease(0.5, af2::Ease::Out, 2.0) - 0.75) < 1e-12);
	CHECK(std::abs(af2::ease(0.5, af2::Ease::InOut, 4.0) - 0.5) < 1e-12 && af2::ease(2.0, af2::Ease::In, 2.0) == 1.0);
}

// S12：薄い縁は、近い形と一緒に塗る
TEST(settle_faint_edges_and_islands) {
	const int w = 40, h = 9;
	af2::ImageF a(w, h, 0.0f), f(w, h, 0.0f), t(w, h, af2::kNever), out;
	for (int y = 0; y < h; y++) {
		for (int x = 2; x < 20; x++) {
			a.at(x, y) = 1.0f;
			f.at(x, y) = 1.0f;
			t.at(x, y) = static_cast<float>(x);
		}
		a.at(20, y) = 0.1f;	 // 薄い縁：F = 0.1 なので T は10遅れる
		f.at(20, y) = 0.1f;
		t.at(20, y) = 29.0f;
	}
	a.at(30, 4) = 0.2f;	 // 離れた薄い点（届かない）
	af2::ImageF t2 = t;
	af2::settle_faint(a, f, t2, out, false, 0.0);
	CHECK(std::abs(t2.at(20, 4) - 20.0f) < 1e-4f && out.at(20, 4) == 1.0f);
	CHECK(t2.at(30, 4) == af2::kNever && t2.at(10, 4) == 10.0f);
	t2 = t;
	af2::settle_faint(a, f, t2, out, true, 0.0, nullptr, 4);
	CHECK(std::abs(t2.at(30, 4) - 30.0f) < 1e-4f);
	t2 = t;
	af2::settle_faint(a, f, t2, out, true, 5.0);	// 距離の上限
	CHECK(t2.at(30, 4) == af2::kNever);
	// 直す所が無ければ何も変えない
	// 縮小した画像の縁のにじみ（1/255 が、透明を挟んで3px外にある）
	af2::ImageF ra = a, rt = t, rf = f;
	ra.at(23, 4) = rf.at(23, 4) = 1.0f / 255.0f;
	rt.at(23, 4) = 700.0f;
	af2::settle_faint(ra, rf, rt, out, false, 0.0);
	CHECK(rt.at(23, 4) <= 23.01f && rt.at(20, 4) == 20.0f);
	af2::ImageF hard(4, 4, 1.0f), ht(4, 4, 2.0f), hs(4, 4, 1.0f);
	af2::settle_faint(hard, hs, ht, out, true, 0.0);
	CHECK(out.empty() && ht.at(1, 1) == 2.0f);
}

// S12：斜めの縁の距離が、段にならない
TEST(smooth_edge_offset_slanted) {
	const int w = 80, h = 80;
	const double c = std::cos(0.06), s = std::sin(0.06);	// 縦に近い縁
	af2::ImageF a(w, h), d, soft;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) a.at(x, y) = static_cast<float>(std::clamp((x - 30.0) * c + (y - 40.0) * s + 0.5, 0.0, 1.0));
	af2::Image<int16_t> dx, dy;
	af2::shape_geometry(a, d, dx, dy);
	af2::smooth_edge_offset(a, soft, 2);
	double raw = 0.0, fixed = 0.0;	// 誤差の平均
	int n = 0;
	for (int y = 20; y < 60; y++) {
		for (int x = 0; x < w - 1; x++) {
			if (d.at(x, y) >= 0.0f) {
				CHECK(soft.at(x, y) == 0.0f);
				continue;
			}
			const double want = (x - 30.0) * c + (y - 40.0) * s;
			if (want > 12.0) continue;
			n++;
			raw += std::abs(-d.at(x, y) - 0.5 - want);
			fixed += std::abs(-d.at(x, y) + soft.at(x, y) - want);
		}
	}
	raw /= n;
	fixed /= n;
	std::printf("  斜めの縁の距離の誤差（平均）：%.3f → %.3f px\n", raw, fixed);
	CHECK(fixed < 0.08 && fixed < raw * 0.3);  // 0 にはならない（段の角では、近いピクセルが斜めになる）
}

// S12：かたまりごとに、別の画像のように解く（計算解像度・輪郭を先に・薄い縁も通す）
TEST(pipeline_parts) {
	const int w = 90, h = 30;
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(w, h, 0.0f);
	for (int y = 5; y < 25; y++) {
		for (int x = 5; x < 25; x++) in.alpha.at(x, y) = 1.0f;
		for (int x = 35; x < 55; x++) in.alpha.at(x, y) = 1.0f;
		for (int x = 59; x < 79; x++) in.alpha.at(x, y) = 1.0f;	// 右の2つの隙間は4px
	}
	in.split_parts = in.pack_parts = true;
	in.border = 0.0;
	in.sec_to_t = [](double s) { return s; };
	in.points.push_back(af2::Source{ 0.0, 0.0, 1.0, 0.0 });
	for (double scale : { 1.0, 0.5, 2.0 }) {
		for (bool outline : { false, true }) {
			in.scale = scale;
			in.outline_first = outline;
			in.outline_width = 4.0;
			in.part_gap = 0.0;
			af2::ArrivalField field;
			af2::ArrivalOutput out;
			af2::compute_arrival(in, field, out, 2);
			CHECK(out.parts.size() == 3 && out.part_visible.size() == 3);
			auto t = [&](int x, int y) { return af2::unpack_arrival_t(out.packed, static_cast<size_t>(y * w + x)); };
			// どのかたまりも同じ形なので、同じ T になる
			CHECK(std::abs(t(6, 15) - t(36, 15)) < 0.1f && std::abs(t(20, 8) - t(74, 8)) < 0.1f);
			if (!outline) CHECK(t(15, 15) < 2.0f && std::abs(t(24, 15) - 9.0f) < 2.0f);
			for (const auto& v : out.part_visible) CHECK(v.all_reached);
			CHECK(std::abs(out.parts[0].area - 400.0) < (scale < 1.0 ? 100.0 : 1.0));	 // 1/2 では縁が2px単位になる
			// 番号は A に入る
			const auto id = [&](int x) { return out.packed.data[static_cast<size_t>(15 * w + x) * 4 + 3]; };
			CHECK(id(10) == id(20) && id(10) != id(40) && id(40) != id(70));
			// 隙間が「まとめる距離」以内なら1つになる
			in.part_gap = 6.0;
			af2::compute_arrival(in, field, out, 2);
			CHECK(out.parts.size() == 2);
		}
	}
}

// S15：重ねる順の入れ替え
TEST(moved_order_swaps_and_stops) {
	using V = std::vector<int>;
	CHECK((af2::moved_order(V{ 1, 2, 3 }, 0, 1) == V{ 2, 1, 3 }));
	CHECK((af2::moved_order(V{ 1, 2, 3 }, 2, 1) == V{ 1, 2, 3 }));	 // いちばん上
	CHECK((af2::moved_order(V{ 1, 2, 3 }, 0, -1) == V{ 1, 2, 3 }));	 // いちばん下
	CHECK((af2::moved_order(V{ 1, 1, 1 }, 2, -1) == V{ 1, 3, 2 }));	 // 同じ値は番号の順。1から振り直す
	CHECK((af2::moved_order(V{ 5, 3, 9 }, 1, 1) == V{ 1, 2, 3 }));
}

// S15：動く点の跡。通った時刻から広がり、点が離れても戻らない
TEST(trail_keeps_painted_area) {
	af2::Trail frames;
	for (int f = 0; f < 5; f++) frames.push_back(af2::TrailPoint{ 10.0 + 20.0 * f, 10.0, 0.0, 40.0 * f, 0.0 });
	const af2::Trail track = af2::connect_trail(frames);
	CHECK(track.size() == 81 && track.front().x == 10.0 && track.back().x == 90.0);
	for (size_t i = 1; i < track.size(); i++) CHECK(std::hypot(track[i].x - track[i - 1].x, track[i].y - track[i - 1].y) <= 1.001 && track[i].t >= track[i - 1].t);
	CHECK(af2::connect_trail(frames, 10).size() <= 16);	 // 数の上限（フレームの点は残す）
	CHECK(af2::connect_trail({ frames[0], frames[0], frames[0] }).size() == 1);	 // 止まっている間は1つ

	af2::ArrivalInput in;
	in.alpha = af2::ImageF(100, 40, 1.0f);
	in.sec_to_t = [](double s) { return s; };
	in.trails.push_back(track);
	af2::ArrivalField field;
	af2::ArrivalOutput out;
	af2::compute_arrival(in, field, out, 2);
	auto t = [&](int x, int y) { return af2::unpack_arrival_t(out.packed, static_cast<size_t>(y) * 100 + static_cast<size_t>(x)); };
	// 先端の速さ1より点（20px / 40）が遅いので、点が着く前に先端が着く
	CHECK(std::abs(t(10, 10) - 0.0f) < 1.5f && std::abs(t(50, 10) - 40.0f) < 2.0f && std::abs(t(10, 35) - 25.0f) < 2.0f);
	// 点が速いとき（20px / 5）は、通った時刻に始まる
	for (auto& q : in.trails[0]) q.t /= 8.0;
	af2::compute_arrival(in, field, out, 2);
	CHECK(std::abs(t(50, 10) - 10.0f) < 1.5f && std::abs(t(89, 10) - 19.75f) < 1.5f);
	// 半径のある点：円が通り過ぎた時刻が、ピクセルごとになめらかに入る。先端の速さ（B）は点の速さになる
	for (auto& q : in.trails[0]) q.radius = 6.0;
	af2::compute_arrival(in, field, out, 2);
	for (int x = 30; x < 80; x++) {
		CHECK(std::abs(t(x, 10) - static_cast<float>((x + 0.5 - 16.0) / 4.0)) < 0.05f);
		CHECK(std::abs(af2::half_to_float(out.packed.data[(10 * 100 + static_cast<size_t>(x)) * 4 + 2]) - 4.0f) < 0.1f);
	}
}

// S15：時刻が進まない間の動き。始まる前に動いた分は数えない。途中なら、次に進んだ時に塗る
TEST(trail_waits_while_time_stops) {
	af2::Trail frames;
	for (int f = 0; f < 4; f++) frames.push_back(af2::TrailPoint{ 20.0 + 5.0 * f, 10.0, 3.0, 0.0, 0.0 });	 // 始まる前
	for (int f = 0; f < 3; f++) frames.push_back(af2::TrailPoint{ 40.0 + 10.0 * f, 10.0, 3.0, 5.0, 0.0 });	 // t = 5 のまま
	frames.push_back(af2::TrailPoint{ 70.0, 10.0, 3.0, 10.0, 0.0 });
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(100, 20, 1.0f);
	in.sec_to_t = [](double s) { return s; };
	in.trails.push_back(af2::connect_trail(frames));
	CHECK(in.trails[0].front().x == 35.0);
	af2::ArrivalField field;
	af2::ArrivalOutput out;
	af2::compute_arrival(in, field, out, 1);
	auto t = [&](int x) { return af2::unpack_arrival_t(out.packed, static_cast<size_t>(1000 + x)); };
	CHECK(t(20) > 10.0f && t(35) < 0.01f);			 // 始まる前に通った所は、始点ではない
	CHECK(t(55) > 5.4f && t(55) <= 6.1f);			 // 止まっている間は塗られず、進んだらすぐ塗られる
	CHECK(t(70) > 6.0f && t(70) <= 10.0f);
}

// S15：割合で持つ時刻は、100%の t と合うまで解く。100%の t = T の最大 + ぼかしなど
TEST(trail_ratio_finds_full) {
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(120, 30, 1.0f);
	in.sec_to_t = [](double s) { return s; };
	in.trail_ratio = true;
	in.trail_soft = 3.0;
	af2::Trail frames;
	for (int f = 0; f <= 20; f++) frames.push_back(af2::TrailPoint{ 6.0 * f, 15.0, 0.0, 0.0, f / 20.0 });
	in.trails.push_back(af2::connect_trail(frames));
	af2::ArrivalField field;
	af2::ArrivalOutput out;
	af2::compute_arrival(in, field, out, 2);
	CHECK(out.full.size() == 1);
	const double full = out.full.empty() ? 0.0 : out.full[0];
	CHECK(std::abs(full - (out.visible.t_max + 3.0)) < full * 0.004 + 0.1);
	// 動かない点だけなら、普通に解いた物と同じ
	in.trails[0].resize(1);
	af2::compute_arrival(in, field, out, 2);
	af2::ArrivalInput plain = in;
	plain.trails.clear();
	plain.trail_ratio = false;
	plain.points.push_back(af2::Source{ 0.0, 15.0, 0.0, 0.0 });
	af2::ArrivalOutput want;
	af2::compute_arrival(plain, field, want, 2);
	CHECK(out.packed.data == want.packed.data);
}

// S15：乱流ノイズが動くとき。止まっている模様なら、普通の速度マップと同じ結果になる
TEST(speed_motion_matches_fixed_map) {
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(90, 60, 1.0f);
	in.sec_to_t = [](double s) { return s; };
	in.points.push_back(af2::Source{ 5.0, 30.0, 1.0, 0.0 });
	in.map_turbulence = true;
	in.map_influence = 100.0;
	in.turbulence.scale = 60.0;
	in.turbulence.complexity = 2;
	af2::ArrivalField field;
	af2::ArrivalOutput fixed, moving;
	af2::compute_arrival(in, field, fixed, 2);
	for (double at : { 0.0, 100.0, 400.0 }) {
		af2::TurbulenceFrame q;
		q.t = at;
		q.params = in.turbulence;
		in.turbulence_frames.push_back(q);
	}
	af2::ArrivalField field2;
	af2::compute_arrival(in, field2, moving, 2);
	double worst = 0.0;
	for (size_t i = 0; i < 90 * 60; i++) worst = std::max(worst, static_cast<double>(std::abs(af2::unpack_arrival_t(fixed.packed, i) - af2::unpack_arrival_t(moving.packed, i))));
	CHECK(fixed.visible.t_max > 100.0f && worst < fixed.visible.t_max * 0.04);	// 粗い格子で持つ分の差だけ
	// 大きい画像で細かい模様でも、持つ量には上限がある
	std::vector<af2::TurbulenceFrame> many(40);
	for (size_t i = 0; i < many.size(); i++) {
		many[i].t = static_cast<double>(i);
		many[i].params.scale = 2.0;
		many[i].params.complexity = 1;
	}
	CHECK(af2::SpeedMotion(1500, 1000, many, 100.0, 4).bytes() < size_t{ 260 } << 20);
}

// S15：手描き。形の中は全部が線の順の T になり、T の範囲は変わらない
TEST(hand_strokes_cover_shape) {
	const int w = 120, h = 60;
	af2::ImageF alpha(w, h, 0.0f), t(w, h, af2::kNever), speed(w, h, 1.0f);
	for (int y = 5; y < 55; y++)
		for (int x = 5; x < 115; x++) {
			alpha.at(x, y) = 1.0f;
			t.at(x, y) = static_cast<float>(x - 5);
		}
	af2::StrokeParams p;
	p.width = 10.0;
	p.gap = 0.5;
	af2::StrokeInk ink;
	const af2::ImageF before = t;
	af2::hand_strokes(alpha, af2::ImageF(), nullptr, 1, p, t, speed, ink, 2);
	float lo = 1e9f, hi = 0.0f, thin = 1.0f;
	for (int y = 5; y < 55; y++)
		for (int x = 5; x < 115; x++) {
			lo = std::min(lo, t.at(x, y));
			hi = std::max(hi, t.at(x, y));
			thin = std::min(thin, ink.last.at(x, y));
			CHECK(ink.last.at(x, y) >= ink.first.at(x, y));
		}
	CHECK(lo >= 0.0f && lo < 1.0f && hi <= 109.01f && hi > 100.0f);
	CHECK(thin > 0.3f);	 // 間隔が太さの半分なら、すき間は残らない
	CHECK(t.at(0, 0) == af2::kNever && ink.first.at(0, 0) == 1.0f);
	// 間隔を広げると、すき間（濃さ0）ができる
	p.gap = 2.0;
	t = before;
	af2::hand_strokes(alpha, af2::ImageF(), nullptr, 1, p, t, speed, ink, 2);
	int gaps = 0;
	for (float v : ink.last.pixels) gaps += v <= 0.0f;
	CHECK(gaps > 1000 && gaps < 4500);
	// スレッドの数で変わらない
	af2::ImageF t1 = before, s1(w, h, 1.0f), t3 = before, s3(w, h, 1.0f);
	af2::StrokeInk i1, i3;
	p.rough = p.grain = 0.5;
	af2::hand_strokes(alpha, af2::ImageF(), nullptr, 1, p, t1, s1, i1, 1);
	af2::hand_strokes(alpha, af2::ImageF(), nullptr, 1, p, t3, s3, i3, 3);
	CHECK(t1.pixels == t3.pixels && i1.first.pixels == i3.first.pixels && i1.last.pixels == i3.last.pixels);
}

// S15：かけら。1つのかけらの中は同じ T になり、時間がたつと全部落ち着く
TEST(shards_split_and_settle) {
	const int w = 100, h = 80;
	for (int shape = 0; shape < 4; shape++) {
		af2::ImageF alpha(w, h, 1.0f), t(w, h), speed(w, h, 0.5f);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) t.at(x, y) = static_cast<float>(x);
		af2::ShardParams p;
		p.size = 20.0;
		p.shape = static_cast<af2::ShardShape>(shape);
		p.width = 30.0;
		af2::ShardMap map;
		af2::split_shards(alpha, nullptr, p, t, speed, map, 2);
		const double area = shape == 3 ? 173.0 : shape == 1 ? 346.0 : 400.0;
		CHECK(map.shards.size() > w * h / area * 0.8 && map.shards.size() < w * h / area * 2.2);
		std::vector<int> count(map.shards.size(), 0);
		for (size_t i = 0; i < t.pixels.size(); i++) {
			const int id = static_cast<int>(af2::half_to_float(map.id[i * 4]) * 1024.0f + af2::half_to_float(map.id[i * 4 + 1]));
			CHECK(id >= 1 && id <= static_cast<int>(map.shards.size()));
			if (id < 1 || id > static_cast<int>(map.shards.size())) break;
			count[static_cast<size_t>(id - 1)]++;
			CHECK(t.pixels[i] == map.shards[static_cast<size_t>(id - 1)].t && speed.pixels[i] == 1.0f);
		}
		af2::ShardPose pose;
		pose.fly = shape % 2 == 1;
		pose.distance = 40.0;
		pose.width = 30.0;
		af2::ShardFrame frame;
		af2::pose_shards(map, { 0.0 }, {}, pose, frame);
		CHECK(!frame.settled && frame.moving == 0);
		af2::pose_shards(map, { 50.0 }, {}, pose, frame);
		CHECK(!frame.settled && frame.moving > 0);
		af2::pose_shards(map, { 130.0 }, {}, pose, frame);
		CHECK(frame.settled && frame.moving == 0);
	}
	// 細かすぎる大きさは、描ける数に収まるまで広げる
	af2::ImageF alpha(400, 300, 1.0f), t(400, 300, 5.0f), speed(400, 300, 1.0f);
	af2::ShardParams p;
	p.size = 1.0;
	af2::ShardMap map;
	af2::split_shards(alpha, nullptr, p, t, speed, map, 2);
	CHECK(map.shards.size() < 400 * 300 / 25 * 1.1);
	af2::ShardFrame frame;
	af2::ShardPose pose;
	pose.width = 10.0;
	af2::pose_shards(map, { 10.0 }, {}, pose, frame);
	float most = 0.0f;
	for (size_t i = 0; i < frame.tiles.tiles.size(); i += 4) most = std::max(most, af2::half_to_float(frame.tiles.tiles[i + 2]));
	CHECK(most < 96.0f);
}

// S15：かけらが画像の外へ出る量は、余白（shard_reach）に収まる
TEST(shards_stay_in_margin) {
	const int w = 160, h = 110;
	for (int shape = 0; shape < 4; shape++) {
		for (double size : { 1.0, 12.0, 45.0, 90.0 }) {
			for (int fly = 0; fly < 2; fly++) {
				af2::ImageF alpha(w, h, 1.0f), t(w, h, 5.0f), speed(w, h, 1.0f);
				af2::ShardParams p;
				p.size = size;
				p.shape = static_cast<af2::ShardShape>(shape);
				p.width = 30.0;
				p.seed = static_cast<uint32_t>(size);
				af2::ShardMap map;
				af2::split_shards(alpha, nullptr, p, t, speed, map, 2);
				af2::ShardPose pose;
				pose.fly = fly == 1;
				pose.distance = 7.0;
				pose.spin_deg = 180.0;
				pose.width = 30.0;
				double out = 0.0;
				for (double now : { 5.1, 7.0, 9.0, 12.0, 20.0 }) {
					af2::ShardFrame frame;
					af2::pose_shards(map, { now }, {}, pose, frame);
					std::vector<std::array<double, 6>> m(map.shards.size() + 1);	// cos, sin, 倍率, ずれ, 動いているか
					for (int k = 0; k < frame.moving; k++) {
						const uint16_t* q = &frame.move[static_cast<size_t>(k) * 4];
						const size_t id = static_cast<size_t>(af2::half_to_float(q[0]) * 1024.0f + af2::half_to_float(q[1]));
						const uint16_t* c = &frame.cells[id * 8];
						m[id] = { af2::half_to_float(c[1]), af2::half_to_float(c[2]), af2::half_to_float(c[3]), af2::half_to_float(q[2]), af2::half_to_float(q[3]), 1.0 };
					}
					for (int y = 0; y < h; y++) {
						for (int x = 0; x < w; x++) {
							const uint16_t* q = &map.id[(static_cast<size_t>(y) * w + x) * 4];
							const size_t id = static_cast<size_t>(af2::half_to_float(q[0]) * 1024.0f + af2::half_to_float(q[1]));
							if (m[id][5] == 0.0) continue;
							const auto& s = map.shards[id - 1];
							const double dx = (x + 0.5 - s.x) * m[id][2], dy = (y + 0.5 - s.y) * m[id][2];
							for (double sign : { -1.0, 1.0 }) {
								const double qx = s.x + m[id][3] + dx * m[id][0] - sign * dy * m[id][1], qy = s.y + m[id][4] + sign * dx * m[id][1] + dy * m[id][0];
								out = std::max({ out, -qx, qx - w, -qy, qy - h });
							}
						}
					}
				}
				const double reach = af2::shard_reach(p, pose, w, h);
				CHECK(out + 0.5 <= reach);
				if (out + 0.5 > reach) std::printf("  shape %d size %.0f fly %d: %.1f > %.1f\n", shape, size, fly, out, reach);
			}
		}
	}
}

// S15：全体が半透明の画像でも、離れた形・ドット絵の角・離れた橋で止まらない
TEST(faint_corner_and_loose_bridge) {
	const int w = 60, h = 40;
	auto box = [&](af2::ImageF& a, int x0, int y0, int x1, int y1) {
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++) a.at(x, y) = 1.0f;
	};
	auto solve = [&](const af2::ArrivalInput& in) {
		af2::ArrivalField f;
		af2::ArrivalOutput out;
		af2::compute_arrival(in, f, out, 2);
		return out;
	};
	auto t_at = [&](const af2::ArrivalOutput& o, int x, int y) { return af2::unpack_arrival_t(o.packed, static_cast<size_t>(y) * w + x); };
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(w, h, 0.0f);
	in.border = 1.0;
	in.bridge_auto = true;
	in.bridge_max_distance = 100.0;
	in.bridge_thickness = 3.0;
	in.points = { af2::Source{ 10.0, 20.0, 1.0, 0.0 } };
	// 角だけで触れた2つの形（片方の点から、もう片方も塗られる）
	box(in.alpha, 5, 5, 25, 25);
	box(in.alpha, 25, 25, 50, 35);
	af2::ArrivalOutput o = solve(in);
	CHECK(t_at(o, 45, 30) != af2::kNever && t_at(o, 45, 30) > 30.0f);
	// 逆向きの角
	af2::ArrivalInput flip = in;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) flip.alpha.at(x, y) = in.alpha.at(w - 1 - x, y);
	flip.points = { af2::Source{ 50.0, 20.0, 1.0, 0.0 } };
	CHECK(t_at(solve(flip), 14, 30) != af2::kNever);
	// 線画の線が形を分けている角には、橋を置かない
	af2::ImageF bridge(w, h, 0.0f), wall(w, h, 0.0f);
	af2::bridge_corners(in.alpha, af2::ImageF(), bridge);
	CHECK(bridge.at(25, 24) == 1.0f && bridge.at(24, 25) == 1.0f);
	bridge = af2::ImageF(w, h, 0.0f);
	wall.at(25, 24) = 1.0f;
	af2::bridge_corners(in.alpha, wall, bridge);
	CHECK(bridge.at(25, 24) == 0.0f && bridge.at(24, 25) == 0.0f);
	// 橋が別の点に角で触れるとき（ジグザグの点）も、全部つながる
	af2::ArrivalInput dots = in;
	dots.alpha = af2::ImageF(w, h, 0.0f);
	dots.split_parts = true;
	dots.source = af2::SourceKind::Edge;
	for (int k = 0; k < 6; k++) dots.alpha.at(10 + (k % 2) * 2 + k / 2, 10 + k) = dots.alpha.at(11, 11) = 1.0f;
	const af2::ArrivalOutput z = solve(dots);
	for (size_t i = 0; i < dots.alpha.pixels.size(); i++)
		if (dots.alpha.pixels[i] > 0.0f) CHECK(af2::unpack_arrival_t(z.packed, i) != af2::kNever);
	// 半透明の画像（割った数を渡す）：境界の強さ100%では、速さは元のアルファのまま
	af2::ArrivalInput faint = in;
	faint.alpha_peak = 0.4;
	const af2::ArrivalOutput q = solve(faint);
	CHECK(q.packed.scale > 0.0f && std::abs(t_at(q, 20, 20) / t_at(o, 20, 20) - 1.0f / 0.4f) < 0.05f);
	CHECK(t_at(q, 45, 30) != af2::kNever);
	// 形に触れていない橋には、点を動かさない
	af2::ArrivalInput loose = in;
	loose.points = { af2::Source{ 55.0, 2.0, 1.0, 0.0 } };
	loose.bridge_lines = { af2::Segment{ 54.0, 3.0, 58.0, 3.0 }, af2::Segment{ 40.0, 30.0, 58.0, 12.0 } };
	const af2::ArrivalOutput l = solve(loose);
	CHECK(t_at(l, 10, 10) != af2::kNever && t_at(l, 45, 30) != af2::kNever);
	af2::ImageF lines(w, h, 0.0f);
	af2::draw_segments(loose.bridge_lines, 3.0, lines);
	af2::drop_loose_bridge(in.alpha, lines);
	CHECK(lines.at(56, 3) == 0.0f && lines.at(54, 16) > 0.5f);	// 形につながる線は、外側も残る
}

// S15：タイルの表。物がかかるタイル全部に、番号の順で並ぶ
TEST(tiles_list_every_box) {
	af2::TileTable t;
	af2::build_tiles({ { 0, 0, 40, 10 }, { 30, 30, 34, 34 }, { -50, -50, -10, -10 }, { 95, 60, 200, 70 } }, 100, 70, 8, t);
	CHECK(t.width == 4 && t.height == 3 && t.count == 2 + 4 + 2 + 2);
	auto items = [&](int x, int y) {
		std::vector<int> o;
		const uint16_t* p = &t.tiles[static_cast<size_t>(y * t.width + x) * 4];
		const int from = static_cast<int>(af2::half_to_float(p[0]) * 1024.0f + af2::half_to_float(p[1])), n = static_cast<int>(af2::half_to_float(p[2]));
		for (int k = from; k < from + n; k++) o.push_back(static_cast<int>(af2::half_to_float(t.list[static_cast<size_t>(k) * 4]) * 1024.0f + af2::half_to_float(t.list[static_cast<size_t>(k) * 4 + 1])));
		return o;
	};
	CHECK((items(0, 0) == std::vector<int>{ 0, 1 }) && (items(1, 1) == std::vector<int>{ 1 }) && (items(3, 2) == std::vector<int>{ 3 }) && items(2, 0).empty());
	// 多すぎるときは、番号の大きい方（上に描く方）を残す
	af2::build_tiles(std::vector<af2::TileBox>(10, af2::TileBox{ 1, 1, 5, 5 }), 32, 32, 3, t);
	CHECK((items(0, 0) == std::vector<int>{ 7, 8, 9 }));
	// 大きい数と小さい数に分けた位置は、正確に戻る
	for (double v : { 0.0, 63.99, 64.0, 4095.5, -3.25 }) {
		uint16_t q[2];
		af2::put_split(q, v, 64.0);
		CHECK(std::abs(af2::half_to_float(q[0]) * 64.0 + af2::half_to_float(q[1]) - v) < 0.04);
	}
}

// S15：粒。形の中から出て、寿命で消え、余白の中に収まる
TEST(grains_fly_and_fade) {
	const int w = 80, h = 60;
	std::vector<uint8_t> alpha(static_cast<size_t>(w) * h, 0);
	for (int y = 10; y < 50; y++)
		for (int x = 10; x < 70; x++) alpha[static_cast<size_t>(y * w + x)] = 255;
	auto t_of = [&](size_t i) { return static_cast<float>(i % static_cast<size_t>(w)); };
	for (int kind = 0; kind < 3; kind++) {
		af2::GrainParams p;
		p.amount = 1.0;
		p.kind = static_cast<af2::GrainKind>(kind);
		p.size = 6.0;
		std::vector<af2::GrainSite> sites;
		af2::grain_sites(alpha.data(), w, h, t_of, [](size_t) { return 0; }, p, sites);
		CHECK(sites.size() > 20);
		for (size_t i = 0; i < sites.size(); i++) {
			CHECK(sites[i].x >= 10.0f && sites[i].x < 70.0f && sites[i].y >= 10.0f && sites[i].y < 50.0f && sites[i].dx > 0.9f);	// 右へ進む先端
			if (i > 0) CHECK(sites[i].t >= sites[i - 1].t);
		}
		const double reach = af2::grain_reach(p);
		for (double age : { 0.0, 0.1, 0.4, 0.79, 0.81 }) {
			std::vector<af2::GrainLive> live;
			for (size_t i = 0; i < sites.size(); i++) live.push_back(af2::GrainLive{ static_cast<int>(i), age });
			af2::GrainFrame frame;
			af2::pose_grains(sites, live, p, w, h, frame);
			if (age > 0.8) CHECK(frame.count == 0);
			if (age == 0.1) CHECK(frame.count > static_cast<int>(sites.size()) / 2);
			for (int k = 0; k < frame.count; k++) {
				const uint16_t* q = &frame.data[static_cast<size_t>(k) * 16];
				const double x = af2::half_to_float(q[0]) * 64.0 + af2::half_to_float(q[1]), y = af2::half_to_float(q[2]) * 64.0 + af2::half_to_float(q[3]);
				const double from_x = af2::half_to_float(q[8]) * 64.0 + af2::half_to_float(q[9]), from_y = af2::half_to_float(q[10]) * 64.0 + af2::half_to_float(q[11]);
				const double length = std::hypot(af2::half_to_float(q[4]), af2::half_to_float(q[5]));
				CHECK(std::hypot(x - from_x, y - from_y) + length <= reach);
			}
		}
	}
}

// S16：退場の時刻。どの遅れでも length 秒で通り抜け、いちばん遅い物が最後のフレームちょうどに終わる
TEST(exit_plan_ends_with_clip) {
	for (double tail : { 0.0, 0.5 }) {
		for (double clip : { 0.4, 2.0, 10.0 }) {
			for (double spread : { 0.0, 0.7, 3.0 }) {
				const af2::ExitPlan p = af2::plan_exit(clip, 1.0, spread, tail);
				CHECK(p.start(0.0) >= -1e-9 && p.end <= clip + 1e-9);
				CHECK(std::abs(p.end + tail * p.squeeze - clip) < 1e-9);
				if (1.0 + spread + tail <= clip) CHECK(p.squeeze == 1.0);
				for (double delay : { 0.0, spread * 0.5, spread }) {
					CHECK(p.progress(p.start(delay), delay) < 1e-9);
					CHECK(p.progress(p.end - (spread - delay) * p.squeeze, delay) == 1.0);
					CHECK(p.progress(clip, delay) == 1.0);
					for (double u : { 0.1, 0.5, 0.9 }) CHECK(std::abs(p.progress(p.sec_at(u, delay), delay) - u) < 1e-9);
				}
			}
		}
	}
	// 先端の t：始まる前は無し、終わったら全部。逆向き（その t を通る進み具合）と合う
	for (auto mode : { af2::Ease::Linear, af2::Ease::In, af2::Ease::Out, af2::Ease::InOut }) {
		std::vector<double> table;
		for (int i = 0; i <= 1000; i++) table.push_back(100.0 * af2::ease(i / 1000.0, mode, 3.0));
		af2::ProgressTimeline ease;
		ease.build(table, 1000.0);
		CHECK(af2::exit_front(ease, 0.0, -5.0, 200.0) == af2::kNoExit);
		CHECK(af2::exit_front(ease, 1.0, -5.0, 200.0) >= 1e29);
		double before = -5.0;
		for (double u = 0.05; u < 0.99; u += 0.05) {
			const double t = af2::exit_front(ease, u, -5.0, 200.0);
			CHECK(t >= before && t <= 200.0);
			CHECK(std::abs(af2::exit_reaching(ease, t, -5.0, 200.0) - u) < 0.01);
			before = t;
		}
	}
	for (auto order : { af2::CharOrder::Forward, af2::CharOrder::Backward, af2::CharOrder::Random, af2::CharOrder::FromCenter, af2::CharOrder::FromOutside }) {
		for (int num = 1; num < 12; num++) {
			double last = 0.0;
			for (int i = 0; i < num; i++) last = std::max(last, af2::char_rank(i, num, order, 7));
			CHECK(last == af2::char_rank_last(num, order));
		}
	}
}

// S16：退場の先端が通る範囲。遅い所では px を F で割り、形の縁だけの遅いピクセルは数えない
TEST(front_range_span) {
	af2::FrontRange r;
	for (int i = 0; i < 1000; i++) r.add(static_cast<float>(i), 1.0f, 1.0f);
	double a = 0.0, b = 0.0;
	r.span(10.0, 20.0, 1e30, 0.0, a, b);
	CHECK(a == -10.0 && b == 1019.0);
	r.span(10.0, 20.0, 300.0, 0.0, a, b);  // 塗りが途中までのとき
	CHECK(a == -10.0 && b == 340.0);
	r.span(10.0, 20.0, 300.0, 50.0, a, b);
	CHECK(a == -10.0 && b == 390.0);
	r.add(0.0f, 0.01f, 0.5f);	// 縁の薄いピクセル
	r.span(10.0, 20.0, 1e30, 0.0, a, b);
	CHECK(a == -10.0 && b == 1019.0);
	for (int i = 0; i < 1000; i++) r.add(static_cast<float>(1000 + i), 0.25f, 1.0f);
	r.span(10.0, 20.0, 1e30, 0.0, a, b);
	CHECK(a == -10.0 && std::abs(b - (1999.0 + 80.0)) < 1e-6);
	// 段の下限は、必ず F 以下で、√2 倍までのずれ
	for (float f = 1.0f; f > 0.006f; f *= 0.97f) {
		const double low = std::exp2(-0.5 * af2::FrontRange::step_of(f));
		CHECK(low <= f * 1.000001 && low * 1.415 >= f);
	}
	af2::FrontRange none;
	none.span(3.0, 4.0, 1e30, 0.0, a, b);
	CHECK(a == -3.0 && b == 4.0);
}

// S16：かけらは、退場の先端が来たら動き出して消える
TEST(shards_leave) {
	const int w = 60, h = 40;
	af2::ImageF alpha(w, h, 1.0f), t(w, h), speed(w, h, 1.0f);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) t.at(x, y) = static_cast<float>(x);
	af2::ShardParams p;
	p.size = 10.0;
	p.width = 20.0;
	af2::ShardMap map;
	af2::split_shards(alpha, nullptr, p, t, speed, map, 1);
	af2::ShardPose pose;
	pose.width = 20.0;
	af2::ShardFrame frame;
	auto state = [&](size_t i) { return af2::half_to_float(frame.cells[(i + 1) * 8]); };
	af2::pose_shards(map, { 1e30 }, { -50.0 }, pose, frame);
	CHECK(frame.settled);
	af2::pose_shards(map, { 1e30 }, { 30.0 }, pose, frame);
	CHECK(!frame.settled && frame.moving > 0);
	for (size_t i = 0; i < map.shards.size(); i++) {
		if (map.shards[i].t > 31.0f) CHECK(state(i) == 2.0f);
		if (map.shards[i].t < 9.0f) CHECK(state(i) == 0.0f);
	}
	af2::pose_shards(map, { 1e30 }, { 1e30 }, pose, frame);
	CHECK(!frame.settled && frame.moving == 0);
	for (size_t i = 0; i < map.shards.size(); i++) CHECK(state(i) == 0.0f);
}

// S16：線画の線は、となりの塗りの先端が過ぎたらすぐ濃くなる（F がほぼ0のままだと、長い間うすい）
TEST(walls_get_unit_speed) {
	af2::ImageF alpha(21, 5, 1.0f), wall(21, 5, 0.0f), t(21, 5), speed(21, 5, 0.5f);
	for (int y = 0; y < 5; y++) {
		for (int x = 0; x < 21; x++) t.at(x, y) = x < 9 ? x * 2.0f : x > 11 ? 40.0f + x : af2::kNever;
		for (int x = 9; x < 12; x++) wall.at(x, y) = 1.0f, speed.at(x, y) = 0.004f;
	}
	af2::fill_walls(alpha, wall, t, nullptr, &speed);
	for (int x = 0; x < 21; x++) CHECK(t.at(x, 2) != af2::kNever && speed.at(x, 2) == (x >= 9 && x < 12 ? 1.0f : 0.5f));
}

// S16：色の境目で分ける
TEST(color_parts_split_and_group) {
	const int w = 60, h = 40;
	af2::ImageF alpha(w, h, 0.0f);
	af2::Image<uint32_t> color(w, h, 0);
	// 左から赤・緑・赤の3つの帯（触れている）と、右端に離れた青。帯の境目に、混ざった色の列
	for (int y = 5; y < 35; y++) {
		for (int x = 0; x < w; x++) {
			if (x >= 48 && x < 52) continue;
			alpha.at(x, y) = 1.0f;
			color.at(x, y) = x < 16 ? 0xff0000u : x == 16 ? 0x808000u : x < 32 ? 0x00ff00u : x < 48 ? 0xff0000u : 0x0000ffu;
		}
	}
	color.at(24, 20) = 0xffffffu;  // 1pxの点
	for (int threads : { 1, 3 }) {
		af2::Image<int32_t> label, part;
		CHECK(af2::color_regions(color, alpha, 0.15, label, threads) >= 4);
		std::vector<af2::Part> parts;
		std::vector<af2::Source> loose;
		af2::split_color_parts(alpha, label, color, 144.0, part, parts, loose, threads);
		CHECK(parts.size() == 4 && loose.empty());
		const int a = part.at(5, 20), b = part.at(24, 10), c = part.at(40, 20), d = part.at(55, 20);
		CHECK(a != b && b != c && a != c && d != a && d != b && d != c);
		CHECK(part.at(24, 20) == b);						// 小さい色は、まわりに入る
		CHECK(part.at(16, 20) == a || part.at(16, 20) == b);  // 混ざった色は、どちらか近い方
		CHECK(part.at(5, 0) == a);							// 形の外は、いちばん近いかたまり
		// 色の平均と、明るい順
		af2::measure_part_colors(alpha, part, color, parts);
		CHECK(parts[static_cast<size_t>(d)].b > 0.99 && parts[static_cast<size_t>(d)].r < 0.01);
		auto r = af2::part_ranks(parts, af2::PartOrder::Bright, 0, w, h);
		CHECK(r[static_cast<size_t>(b)] < r[static_cast<size_t>(a)] && r[static_cast<size_t>(a)] < r[static_cast<size_t>(d)]);
		r = af2::part_ranks(parts, af2::PartOrder::Dark, 0, w, h);
		CHECK(r[static_cast<size_t>(d)] == 0.0 && r[static_cast<size_t>(a)] < r[static_cast<size_t>(b)]);
		// 同じ色を一緒に：2つの赤が同じ順位になる
		af2::group_same_color(parts, 0.15);
		CHECK(parts[static_cast<size_t>(a)].group == parts[static_cast<size_t>(c)].group && parts[static_cast<size_t>(a)].group != parts[static_cast<size_t>(b)].group);
		for (auto order : { af2::PartOrder::Large, af2::PartOrder::Small, af2::PartOrder::Random, af2::PartOrder::Bright, af2::PartOrder::Dark }) {
			r = af2::part_ranks(parts, order, 3, w, h);
			CHECK(r[static_cast<size_t>(a)] == r[static_cast<size_t>(c)] && r[static_cast<size_t>(a)] != r[static_cast<size_t>(b)] && *std::max_element(r.begin(), r.end()) == 2.0);
		}
	}
}

// S16：色ごとでは、塗りがとなりの色へ入らない。どの色も、自分の始点から塗られる
TEST(color_parts_do_not_leak) {
	const int w = 90, h = 30;
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(w, h, 0.0f);
	in.color = af2::Image<uint32_t>(w, h, 0);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			in.alpha.at(x, y) = 1.0f;
			in.color.at(x, y) = x < 30 ? 0xd02020u : x < 60 ? 0x20c040u : 0x2040d0u;
		}
	}
	in.split_parts = in.pack_parts = true;
	in.part_split = af2::PartSplit::Color;
	in.part_color = 0.15;
	in.border = 1.0;
	in.sec_to_t = [](double s) { return s; };
	in.points.push_back(af2::Source{ 0.0, 0.0, 1.0, 0.0 });
	for (double scale : { 1.0, 0.5, 2.0 }) {
		in.scale = scale;
		af2::ArrivalField field;
		af2::ArrivalOutput out;
		af2::compute_arrival(in, field, out, 2);
		CHECK(out.parts.size() == 3);
		auto t = [&](int x, int y) { return af2::unpack_arrival_t(out.packed, static_cast<size_t>(y * w + x)); };
		for (int k = 0; k < 3; k++) {
			CHECK(t(15 + 30 * k, 15) < 2.5f);	 // それぞれの真ん中から始まる
			for (int y = 1; y < h; y += 7)
				for (int x = 2; x < 28; x += 5) CHECK(std::abs(t(x + 30 * k, y) - std::hypot(x - 15.0, y - 15.0)) < 3.0);
		}
		for (const auto& v : out.part_visible) CHECK(v.all_reached);
	}
}

// S16：かたまりが上限（4096）を超えても、全部に始点がある
TEST(too_many_parts_still_fill) {
	const int n = 70;
	af2::ImageF reach(n * 3, n * 3, 0.0f);
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++) reach.at(x * 3 + 1, y * 3 + 1) = 1.0f;
	af2::Image<int32_t> part;
	std::vector<af2::Part> parts;
	std::vector<af2::Source> loose;
	af2::split_parts(reach, part, parts, loose);
	CHECK(static_cast<int>(parts.size()) == af2::kMaxParts && static_cast<int>(loose.size()) >= n * n - af2::kMaxParts);
	for (const auto& s : loose) CHECK(reach.at(static_cast<int>(s.x), static_cast<int>(s.y)) == 1.0f && part.at(static_cast<int>(s.x), static_cast<int>(s.y)) == af2::kMaxParts - 1);
}

// S15：入力の画像の要約は、1ピクセルの違いも見つける
TEST(digest_finds_changes) {
	const int w = 50, h = 35;
	std::vector<uint16_t> image(static_cast<size_t>(w) * h * 4);
	for (size_t i = 0; i < image.size(); i++) image[i] = af2::float_to_half(static_cast<float>((i * 7919) % 256) / 255.0f);
	std::vector<uint16_t> a, b, c;
	af2::digest_image(image.data(), w, h, false, a);
	CHECK(a.size() == 4u * 3u * 4u);
	for (size_t i = 0; i < static_cast<size_t>(w) * h; i += 13) {
		std::vector<uint16_t> other = image;
		other[i * 4 + 1] = af2::float_to_half(0.001f);	 // 色だけ
		af2::digest_image(other.data(), w, h, false, b);
		CHECK(a == b);
		af2::digest_image(image.data(), w, h, true, b);
		af2::digest_image(other.data(), w, h, true, c);
		CHECK(b != c || image[i * 4 + 1] == 0);
		other[i * 4 + 3] = af2::float_to_half(af2::half_to_float(image[i * 4 + 3]) > 0.5f ? 0.25f : 0.75f);
		af2::digest_image(other.data(), w, h, false, b);
		CHECK(a != b);
	}
}

// S17：止まっている設定を何フレーム分渡しても、移動なしの始点と同じ時刻になる
TEST(moving_seeds_match_still_seeds) {
	const int w = 90, h = 60;
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(w, h, 0.0f);
	in.source_value = af2::ImageF(w, h, 0.0f);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			in.alpha.at(x, y) = (x > 5 && x < 40 && y > 8) || (x > 52 && x < 84 && y < 50) ? 1.0f : 0.0f;
			in.source_value.at(x, y) = static_cast<float>((x * 3 + y * 5) % 97) / 97.0f;
		}
	in.sec_to_t = [](double s) { return s * 30.0; };
	in.noise.scale = 40.0;
	in.edge_angle = 30.0;
	std::vector<af2::SeedFrame> still;
	for (int f = 0; f < 3; f++) {
		af2::SeedFrame q;
		q.at.t = f * 10.0;
		q.noise = in.noise;
		q.value_duration = in.value_duration;
		q.value_contrast = in.value_contrast;
		q.edge_angle = in.edge_angle;
		still.push_back(q);
	}
	for (const double scale : { 1.0, 0.5, 2.0 })
		for (const af2::SourceKind kind : { af2::SourceKind::Noise, af2::SourceKind::Brightness, af2::SourceKind::Edge }) {
			in.source = kind;
			in.scale = scale;
			af2::ArrivalField field;
			af2::ArrivalOutput a, b;
			in.seed_frames.clear();
			af2::compute_arrival(in, field, a, 2);
			in.seed_frames = still;
			af2::compute_arrival(in, field, b, 2);
			float worst = 0.0f;
			for (size_t i = 0; i < in.alpha.pixels.size(); i++)
				if (in.alpha.pixels[i] > 0.0f) worst = std::max(worst, std::abs(af2::unpack_arrival_t(a.packed, i) - af2::unpack_arrival_t(b.packed, i)));
			CHECK(worst < (kind == af2::SourceKind::Noise ? 2.0f : 0.01f));	 // ノイズの模様は粗い格子で読む
		}
}

// S17：明るさ始点のコントラストが途中で変わるときは、「待つ時間」に時刻が追いついた所から
TEST(moving_value_seeds_cross_in_time) {
	af2::ImageF value(3, 1, 0.0f), alpha(3, 1, 1.0f), initial;
	value.at(0, 0) = 1.0f;
	value.at(1, 0) = 0.75f;
	std::vector<af2::SeedFrame> frames(2);
	frames[0].value_contrast = 0.0;	 // 全部が同じ値 = 待たない
	frames[0].at.t = 0.0;
	frames[1].at.t = 10.0;
	const af2::SeedTrail zero = af2::value_trail(value, alpha, false, frames, 1.0, [](double s) { return s * 100.0; }, nullptr, 1);
	zero.solve({ 1.0 }, initial);
	for (float t : initial.pixels) CHECK(t == 0.0f);
	// 100% → 0%：待つ時間 50 → 0（真ん中のピクセル）。時刻 10x と 50(1 − x) が会う所
	std::swap(frames[0].value_contrast, frames[1].value_contrast);
	const af2::SeedTrail fall = af2::value_trail(value, alpha, false, frames, 1.0, [](double s) { return s * 100.0; }, nullptr, 1);
	fall.solve({ 1.0 }, initial);
	CHECK(initial.at(0, 0) == 0.0f && std::abs(initial.at(1, 0) - 10.0f * 50.0f / 60.0f) < 0.1f && std::abs(initial.at(2, 0) - 10.0f * 200.0f / 210.0f) < 0.1f);
}

// S17：動くレイヤーの跡。通った時刻から始まり、離れても、消えても戻らない
TEST(moving_layer_leaves_trail) {
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(120, 40, 1.0f);
	in.sec_to_t = [](double s) { return s; };
	in.source = af2::SourceKind::Layer;
	in.layer_value = af2::ImageF(10, 10, 1.0f);
	for (int f = 0; f <= 10; f++) {
		af2::PoseFrame q;
		q.at.t = f;
		q.place.on = f <= 6;  // 途中で消える
		q.place.x = 50.0 - 10.0 * f;  // 左から右へ、1フレームに 10px
		in.source_poses.push_back(q);
	}
	for (const double scale : { 1.0, 0.5 }) {
		in.scale = scale;
		af2::ArrivalField field;
		af2::ArrivalOutput out;
		af2::compute_arrival(in, field, out, 2);
		auto t = [&](int x, int y) { return af2::unpack_arrival_t(out.packed, static_cast<size_t>(y) * 120 + static_cast<size_t>(x)); };
		// 右の縁は 15 + 10t。t = 6 で x = 75 まで。その先は、先端の速さ1で広がる
		for (int x = 20; x < 70; x += 5) CHECK(std::abs(t(x, 20) - static_cast<float>(x + 0.5 - 15.0) / 10.0f) < 0.4f);
		CHECK(std::abs(t(95, 20) - (6.0f + 20.5f)) < 2.5f);
		CHECK(std::abs(t(40, 35) - (2.5f + 10.5f)) < 2.5f);
	}
}

// S17：影響度とレイヤーの速度マップに移動があるとき、先端が着いた時の速さになる
TEST(moving_maps_use_value_at_arrival) {
	af2::ArrivalInput in;
	in.alpha = af2::ImageF(200, 9, 1.0f);
	in.sec_to_t = [](double s) { return s; };
	in.points.push_back(af2::Source{ 0.5, 4.5, 0.0, 0.0 });
	in.map_layer = af2::ImageF(400, 40, 0.0f);	// 全体を遅くする
	in.map_influence = 100.0;
	for (int f = 0; f < 2; f++) in.influence_frames.push_back(af2::InfluenceFrame{ af2::TrailTime{ f == 0 ? 50.0 : 50.001, 0.0 }, f == 0 ? 0.0 : 100.0 });
	af2::ArrivalField field;
	af2::ArrivalOutput out;
	af2::compute_arrival(in, field, out, 1);
	auto t = [&](int x) { return af2::unpack_arrival_t(out.packed, static_cast<size_t>(4) * 200 + static_cast<size_t>(x)); };
	const float slow = std::exp(1.5f);
	CHECK(std::abs(t(40) - 40.0f) < 1.5f && std::abs(t(100) - (50.0f + 50.0f * slow)) < 6.0f);
	// 途中で画面から消えるレイヤー：消えた後は、影響なし
	in.influence_frames.clear();
	for (int f = 0; f < 2; f++) {
		af2::PoseFrame q;
		q.at.t = f * 100.0;
		q.place.on = f == 0;
		in.map_poses.push_back(q);
	}
	af2::compute_arrival(in, field, out, 1);
	const float edge = 100.0f / slow;
	CHECK(std::abs(t(static_cast<int>(edge) - 5) - (edge - 5.0f) * slow) < 8.0f && std::abs(t(150) - (100.0f + 150.0f - edge)) < 6.0f);
}


int main() {
	for (auto& t : registry()) {
		int before = g_failures;
		t.fn();
		std::printf("%s %s\n", g_failures == before ? "OK" : "NG", t.name);
	}
	std::printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
