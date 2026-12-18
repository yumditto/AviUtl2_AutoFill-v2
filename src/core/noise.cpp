#include "core/noise.h"

#include <algorithm>
#include <cmath>

namespace af2 {

namespace {

double fade(double t) { return t * t * t * (t * (t * 6.0 - 15.0) + 10.0); }
double lerp(double a, double b, double t) { return a + (b - a) * t; }

double grad(int hash, double x, double y, double z) {
	// 立方体の辺の中点への12方向（+4つの重複）
	switch (hash & 15) {
	case 0: return x + y;
	case 1: return -x + y;
	case 2: return x - y;
	case 3: return -x - y;
	case 4: return x + z;
	case 5: return -x + z;
	case 6: return x - z;
	case 7: return -x - z;
	case 8: return y + z;
	case 9: return -y + z;
	case 10: return y - z;
	case 11: return -y - z;
	case 12: return x + y;
	case 13: return -y + z;
	case 14: return -x + y;
	default: return -y - z;
	}
}

} // namespace

FractalNoise::FractalNoise(uint32_t seed) {
	uint8_t p[256];
	for (int i = 0; i < 256; i++) p[i] = static_cast<uint8_t>(i);
	uint32_t s = seed * 2654435761u + 0x9e3779b9u;
	if (s == 0) s = 1;
	for (int i = 255; i > 0; i--) {
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		const int j = static_cast<int>(s % static_cast<uint32_t>(i + 1));
		std::swap(p[i], p[j]);
	}
	for (int i = 0; i < 512; i++) perm_[i] = p[i & 255];
}

double FractalNoise::gradient_noise(double x, double y, double z) const {
	const double fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
	const int X = static_cast<int>(fx) & 255, Y = static_cast<int>(fy) & 255, Z = static_cast<int>(fz) & 255;
	x -= fx;
	y -= fy;
	z -= fz;
	const double u = fade(x), v = fade(y), w = fade(z);
	const int A = perm_[X] + Y, AA = perm_[A] + Z, AB = perm_[A + 1] + Z;
	const int B = perm_[X + 1] + Y, BA = perm_[B] + Z, BB = perm_[B + 1] + Z;
	return lerp(lerp(lerp(grad(perm_[AA], x, y, z), grad(perm_[BA], x - 1, y, z), u),
					 lerp(grad(perm_[AB], x, y - 1, z), grad(perm_[BB], x - 1, y - 1, z), u), v),
				lerp(lerp(grad(perm_[AA + 1], x, y, z - 1), grad(perm_[BA + 1], x - 1, y, z - 1), u),
					 lerp(grad(perm_[AB + 1], x, y - 1, z - 1), grad(perm_[BB + 1], x - 1, y - 1, z - 1), u), v),
				w);
}

double FractalNoise::fbm(double x, double y, double z, int octaves) const {
	octaves = std::clamp(octaves, 1, 10);
	double sum = 0.0, amp = 1.0, norm = 0.0;
	for (int i = 0; i < octaves; i++) {
		// オクターブごとに少しずらして、格子の目が重ならないようにする
		sum += amp * gradient_noise(x + i * 17.31, y + i * 31.17, z + i * 7.73);
		norm += amp;
		amp *= 0.5;
		x *= 2.0;
		y *= 2.0;
		z *= 2.0;
	}
	return sum / norm;
}

double FractalNoise::value01(double x, double y, double z, int octaves, double contrast_percent) const {
	// グラディエントノイズの値はほぼ ±0.5 に収まるので、1.0倍で 0〜1 のおおよそ全体に広がる
	const double v = fbm(x, y, z, octaves) * (contrast_percent / 100.0);
	return std::clamp(0.5 + v, 0.0, 1.0);
}

} // namespace af2
