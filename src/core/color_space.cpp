#include "core/color_space.h"

#include <algorithm>
#include <cmath>

namespace af2 {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Vec {
	double x, y, z;
};

double to_linear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
double from_linear(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055; }

Vec linear_of(const float c[3]) { return Vec{ to_linear(c[0]), to_linear(c[1]), to_linear(c[2]) }; }

// OKLab（Björn Ottosson、https://bottosson.github.io/posts/oklab/ の式）
Vec lab_of(const float c[3]) {
	const Vec v = linear_of(c);
	const double l = std::cbrt(0.4122214708 * v.x + 0.5363325363 * v.y + 0.0514459929 * v.z);
	const double m = std::cbrt(0.2119034982 * v.x + 0.6806995451 * v.y + 0.1073969566 * v.z);
	const double s = std::cbrt(0.0883024619 * v.x + 0.2817188376 * v.y + 0.6299787005 * v.z);
	return Vec{ 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
				0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s };
}
Vec linear_from_lab(const Vec& v) {
	const double l = std::pow(v.x + 0.3963377774 * v.y + 0.2158037573 * v.z, 3.0);
	const double m = std::pow(v.x - 0.1055613458 * v.y - 0.0638541728 * v.z, 3.0);
	const double s = std::pow(v.x - 0.0894841775 * v.y - 1.2914855480 * v.z, 3.0);
	return Vec{ 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s, -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
				-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s };
}

// x = 色相（0〜1）、y = 彩度、z = 明度
Vec hsv_of(const float c[3]) {
	const double r = c[0], g = c[1], b = c[2], top = std::max({ r, g, b }), d = top - std::min({ r, g, b });
	double h = 0.0;
	if (d > 0.0) {
		if (top == r) h = (g - b) / d;
		else if (top == g) h = 2.0 + (b - r) / d;
		else h = 4.0 + (r - g) / d;
		h /= 6.0;
		h -= std::floor(h);
	}
	return Vec{ h, top > 0.0 ? d / top : 0.0, top };
}
Vec rgb_from_hsv(const Vec& v) {
	auto channel = [&](double n) {
		const double k = std::fmod(n + v.x * 6.0, 6.0);
		return v.z - v.z * v.y * std::clamp(std::min(k, 4.0 - k), 0.0, 1.0);
	};
	return Vec{ channel(5.0), channel(3.0), channel(1.0) };
}

double lerp(double a, double b, double w) { return a + (b - a) * w; }

// 色相（1で1回転）を混ぜる。色の無い方（白・黒・灰色）は、相手の色相を使う
double mix_hue(double a, double b, bool a_gray, bool b_gray, double w, bool far) {
	if (a_gray) a = b;
	if (b_gray) b = a;
	double d = b - a;
	d -= std::round(d);	 // −0.5〜0.5（近い方）
	if (far && std::abs(d) > 1e-6) d += d > 0.0 ? -1.0 : 1.0;
	const double h = a + d * w;
	return h - std::floor(h);
}

} // namespace

void mix_color(ColorSpace space, const float a[3], const float b[3], float w, float out[3]) {
	if (space == ColorSpace::Rgb) {
		for (int i = 0; i < 3; i++) out[i] = a[i] + (b[i] - a[i]) * w;
		return;
	}
	if (w <= 0.0f || w >= 1.0f) {
		std::copy_n(w <= 0.0f ? a : b, 3, out);
		return;
	}
	Vec c{};
	if (space == ColorSpace::Hsv || space == ColorSpace::HsvLong) {
		const Vec p = hsv_of(a), q = hsv_of(b);
		c = rgb_from_hsv(Vec{ mix_hue(p.x, q.x, p.y < 1e-3, q.y < 1e-3, w, space == ColorSpace::HsvLong), lerp(p.y, q.y, w), lerp(p.z, q.z, w) });
	} else {
		Vec v{};
		if (space == ColorSpace::Linear) {
			const Vec p = linear_of(a), q = linear_of(b);
			v = Vec{ lerp(p.x, q.x, w), lerp(p.y, q.y, w), lerp(p.z, q.z, w) };
		} else {
			const Vec p = lab_of(a), q = lab_of(b);
			Vec m{ lerp(p.x, q.x, w), lerp(p.y, q.y, w), lerp(p.z, q.z, w) };
			if (space == ColorSpace::OkLch) {
				const double cp = std::hypot(p.y, p.z), cq = std::hypot(q.y, q.z), chroma = lerp(cp, cq, w);
				const double h = mix_hue(std::atan2(p.z, p.y) / (2.0 * kPi), std::atan2(q.z, q.y) / (2.0 * kPi), cp < 1e-3, cq < 1e-3, w, false) * 2.0 * kPi;
				m.y = chroma * std::cos(h);
				m.z = chroma * std::sin(h);
			}
			v = linear_from_lab(m);
		}
		c = Vec{ from_linear(std::clamp(v.x, 0.0, 1.0)), from_linear(std::clamp(v.y, 0.0, 1.0)), from_linear(std::clamp(v.z, 0.0, 1.0)) };
	}
	out[0] = static_cast<float>(std::clamp(c.x, 0.0, 1.0));
	out[1] = static_cast<float>(std::clamp(c.y, 0.0, 1.0));
	out[2] = static_cast<float>(std::clamp(c.z, 0.0, 1.0));
}

} // namespace af2
