// af2cli：AviUtl2なしで core の処理をPNGで確かめるためのプログラム
//
//   af2cli gen-circle <out.png> <size>          テスト用の円（ふちは半透明）を作る
//   af2cli alpha <in.png> <out.png>             アルファを白黒で書き出す
//   af2cli pad <in.png> <out.png> <margin>      上下左右に透明の余白を足す
//
// 段階が進むごとに、T・速度マップ・ブリッジ・塗りの連番などのコマンドを足す
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "core/image.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image.h"
#include "stb_image_write.h"

namespace {

bool load_png(const char* path, af2::ImageRgba8& out) {
	int w = 0, h = 0, n = 0;
	unsigned char* data = stbi_load(path, &w, &h, &n, 4);
	if (!data) {
		std::fprintf(stderr, "読み込めません: %s\n", path);
		return false;
	}
	out = af2::ImageRgba8(w, h);
	std::memcpy(out.pixels.data(), data, static_cast<size_t>(w) * h * 4);
	stbi_image_free(data);
	return true;
}

bool save_png(const char* path, const af2::ImageRgba8& img) {
	if (!stbi_write_png(path, img.width, img.height, 4, img.pixels.data(), img.width * 4)) {
		std::fprintf(stderr, "書き出せません: %s\n", path);
		return false;
	}
	return true;
}

int cmd_gen_circle(int argc, char** argv) {
	if (argc < 4) return 2;
	int size = std::atoi(argv[3]);
	if (size <= 0 || size > 16384) return 2;
	af2::ImageRgba8 img(size, size, af2::Rgba8{ 0, 0, 0, 0 });
	double c = (size - 1) * 0.5;
	double r = size * 0.4;
	for (int y = 0; y < size; y++) {
		for (int x = 0; x < size; x++) {
			double d = std::hypot(x - c, y - c);
			double a = std::clamp(r - d + 0.5, 0.0, 1.0);
			auto v = static_cast<uint8_t>(std::lround(a * 255.0));
			img.at(x, y) = af2::Rgba8{ 255, 200, 64, v };
		}
	}
	return save_png(argv[2], img) ? 0 : 1;
}

int cmd_alpha(int argc, char** argv) {
	if (argc < 4) return 2;
	af2::ImageRgba8 img;
	if (!load_png(argv[2], img)) return 1;
	for (auto& p : img.pixels) p = af2::Rgba8{ p.a, p.a, p.a, 255 };
	return save_png(argv[3], img) ? 0 : 1;
}

int cmd_pad(int argc, char** argv) {
	if (argc < 5) return 2;
	af2::ImageRgba8 img;
	if (!load_png(argv[2], img)) return 1;
	int m = std::atoi(argv[4]);
	if (m < 0 || m > 4096) return 2;
	af2::ImageRgba8 out(img.width + 2 * m, img.height + 2 * m, af2::Rgba8{ 0, 0, 0, 0 });
	for (int y = 0; y < img.height; y++) {
		for (int x = 0; x < img.width; x++) out.at(x + m, y + m) = img.at(x, y);
	}
	return save_png(argv[3], out) ? 0 : 1;
}

void usage() {
	std::fprintf(stderr,
				 "使い方:\n"
				 "  af2cli gen-circle <out.png> <size>\n"
				 "  af2cli alpha <in.png> <out.png>\n"
				 "  af2cli pad <in.png> <out.png> <margin>\n");
}

} // namespace

int main(int argc, char** argv) {
	if (argc < 2) {
		usage();
		return 2;
	}
	std::string cmd = argv[1];
	int rc = 2;
	if (cmd == "gen-circle") rc = cmd_gen_circle(argc, argv);
	else if (cmd == "alpha") rc = cmd_alpha(argc, argv);
	else if (cmd == "pad") rc = cmd_pad(argc, argv);
	if (rc == 2) usage();
	return rc;
}
