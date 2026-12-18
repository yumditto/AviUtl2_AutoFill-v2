// core の単体テスト（外部ライブラリなし）
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include "core/float_pack.h"
#include "core/hash.h"
#include "core/arrival.h"
#include "core/fmm.h"
#include "core/half.h"
#include "core/margin.h"
#include "core/speed_table.h"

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

int main() {
	for (auto& t : registry()) {
		int before = g_failures;
		t.fn();
		std::printf("%s %s\n", g_failures == before ? "OK" : "NG", t.name);
	}
	std::printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
