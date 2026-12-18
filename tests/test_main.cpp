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
#include "core/margin.h"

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

int main() {
	for (auto& t : registry()) {
		int before = g_failures;
		t.fn();
		std::printf("%s %s\n", g_failures == before ? "OK" : "NG", t.name);
	}
	std::printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
