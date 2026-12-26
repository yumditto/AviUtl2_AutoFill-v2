// af2cli：AviUtl2なしで core の処理をPNGで確かめるためのプログラム
//
//   af2cli gen-circle <out.png> <size>          テスト用の円（ふちは半透明）を作る
//   af2cli alpha <in.png> <out.png>             アルファを白黒で書き出す
//   af2cli pad <in.png> <out.png> <margin>      上下左右に透明の余白を足す
//   af2cli gen-square <out.png> <size>          テスト用の四角
//   af2cli gen-maze <out.png> <cells> <cell_px> <seed>   テスト用の迷路（通路が不透明）
//   af2cli arrival <in.png> <out_prefix> [x y radius border speed fps seconds aa]
//         T を計算して、<prefix>_T.png（到達時間の色の帯）と <prefix>_s<秒>.png（各秒の絵）を書き出す
//         x・y は画像の中心を0とする座標（AviUtl2の始点の位置と同じ）
//   af2cli arrival-points <in.png> <out_prefix> "x,y,半径,遅延;…" [border speed fps seconds]   点を複数
//   af2cli arrival-noise <in.png> <out_prefix> [duration complexity scale contrast seed evolution border speed fps seconds]
//         ノイズ始点。<prefix>_seeds.png に始点の強さ（赤）も出す
//   af2cli arrival-map <in.png> <out_prefix> <border,flow|edges,turb> [influence lines x y speed fps seconds]
//         速度マップ。<prefix>_map.png に掛け合わせたマップ（白が速い）
//
// 段階が進むごとに、T・速度マップ・ブリッジ・塗りの連番などのコマンドを足す
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <chrono>
#include <vector>

#include "core/arrival.h"
#include "core/bridge.h"
#include "core/distance.h"
#include "core/fill.h"
#include "core/fmm.h"
#include "core/half.h"
#include "core/image.h"
#include "core/parallel.h"
#include "core/color_channel.h"
#include "core/pipeline.h"
#include "core/seeds.h"
#include "core/speed_map.h"
#include "core/speed_table.h"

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


int cmd_gen_square(int argc, char** argv) {
	if (argc < 4) return 2;
	int size = std::atoi(argv[3]);
	if (size <= 0 || size > 16384) return 2;
	af2::ImageRgba8 img(size, size, af2::Rgba8{ 0, 0, 0, 0 });
	const int m = size / 5;
	for (int y = m; y < size - m; y++)
		for (int x = m; x < size - m; x++) img.at(x, y) = af2::Rgba8{ 64, 160, 255, 255 };
	return save_png(argv[2], img) ? 0 : 1;
}

// 穴掘り法の迷路。通路（不透明）を塗りが進む
int cmd_gen_maze(int argc, char** argv) {
	if (argc < 6) return 2;
	const int cells = std::atoi(argv[3]);
	const int cell = std::atoi(argv[4]);
	uint32_t seed = static_cast<uint32_t>(std::strtoul(argv[5], nullptr, 10)) | 1u;
	if (cells < 2 || cells > 200 || cell < 2 || cell > 64) return 2;
	const int size = (cells * 2 + 1) * cell;
	af2::ImageRgba8 img(size, size, af2::Rgba8{ 0, 0, 0, 0 });
	auto open = [&](int gx, int gy) {
		for (int y = 0; y < cell; y++)
			for (int x = 0; x < cell; x++) img.at(gx * cell + x, gy * cell + y) = af2::Rgba8{ 240, 240, 240, 255 };
	};
	auto rnd = [&]() {
		seed ^= seed << 13;
		seed ^= seed >> 17;
		seed ^= seed << 5;
		return seed;
	};
	std::vector<char> seen(static_cast<size_t>(cells * cells), 0);
	std::vector<std::pair<int, int>> stack{ { 0, 0 } };
	seen[0] = 1;
	open(1, 1);
	while (!stack.empty()) {
		auto [cx, cy] = stack.back();
		int cand[4][2];
		int nc = 0;
		const int d[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
		for (auto& v : d) {
			const int nx = cx + v[0], ny = cy + v[1];
			if (nx < 0 || ny < 0 || nx >= cells || ny >= cells || seen[static_cast<size_t>(ny * cells + nx)]) continue;
			cand[nc][0] = nx;
			cand[nc][1] = ny;
			nc++;
		}
		if (nc == 0) {
			stack.pop_back();
			continue;
		}
		const int k = static_cast<int>(rnd() % static_cast<uint32_t>(nc));
		const int nx = cand[k][0], ny = cand[k][1];
		seen[static_cast<size_t>(ny * cells + nx)] = 1;
		open(cx * 2 + 1 + (nx - cx), cy * 2 + 1 + (ny - cy));
		open(nx * 2 + 1, ny * 2 + 1);
		stack.push_back({ nx, ny });
	}
	return save_png(argv[2], img) ? 0 : 1;
}

af2::Rgba8 band_color(float t, float t_max) {
	// 10本の色の帯（赤→黄→緑→水色→青→紫）
	const float u = t_max > 0 ? t / t_max : 0.0f;
	const float band = std::floor(u * 10.0f) / 10.0f;
	const float h = band * 5.0f;
	const float r = std::clamp(std::fabs(h - 3.0f) - 1.0f, 0.0f, 1.0f);
	const float g = std::clamp(2.0f - std::fabs(h - 2.0f), 0.0f, 1.0f);
	const float b = std::clamp(2.0f - std::fabs(h - 4.0f), 0.0f, 1.0f);
	const float shade = (static_cast<int>(u * 10.0f) % 2) ? 0.8f : 1.0f;
	return af2::Rgba8{ static_cast<uint8_t>(r * 255 * shade), static_cast<uint8_t>(g * 255 * shade), static_cast<uint8_t>(b * 255 * shade), 255 };
}

// T と F から、<prefix>_T.png（色の帯）、<prefix>_seeds.png（始点の強さ）、<prefix>_s<秒>.png を書き出す
bool write_outputs(const af2::ImageRgba8& img, const af2::ImageF& alpha, const af2::ImageF& t, const af2::ImageF& f,
				   const af2::ImageF* strength, const std::string& prefix, const af2::SpeedTable& table, int seconds, bool aa) {
	// GPUと同じ詰め方を通してから使う（詰め方の誤差も絵に出す）
	af2::PackedArrival packed;
	af2::pack_arrival(t, f, packed, strength);
	const float vis_max = af2::visible_t_max(alpha, t);

	af2::ImageRgba8 bands(img.width, img.height);
	af2::ImageRgba8 seeds(img.width, img.height);
	for (size_t i = 0; i < img.pixels.size(); i++) {
		const float tv = af2::unpack_arrival_t(packed, i);
		if (alpha.pixels[i] <= 0.0f) bands.pixels[i] = af2::Rgba8{ 0, 0, 0, 255 };
		else if (tv == af2::kNever) bands.pixels[i] = af2::Rgba8{ 128, 128, 128, 255 };
		else bands.pixels[i] = band_color(tv, vis_max);
		const float sv = af2::half_to_float(packed.data[i * 4 + 3]) - 1.0f;
		const auto g = static_cast<uint8_t>(img.pixels[i].a * 0.35);
		seeds.pixels[i] = af2::Rgba8{ static_cast<uint8_t>(g + (255 - g) * sv), static_cast<uint8_t>(g * (1 - sv)),
									  static_cast<uint8_t>(g * (1 - sv)), 255 };
	}
	if (!save_png((prefix + "_T.png").c_str(), bands)) return false;
	if (strength && !save_png((prefix + "_seeds.png").c_str(), seeds)) return false;

	for (int sec = 0; sec <= seconds; sec++) {
		const double tn = table.t_at_sec(sec);
		af2::ImageRgba8 out(img.width, img.height, af2::Rgba8{ 0, 0, 0, 255 });
		for (size_t i = 0; i < img.pixels.size(); i++) {
			const float tv = af2::unpack_arrival_t(packed, i);
			if (tv == af2::kNever) continue;
			const float fv = af2::half_to_float(packed.data[i * 4 + 2]);
			const double cov = aa ? std::clamp((tn - tv) * fv + 0.5, 0.0, 1.0) : (tv <= tn ? 1.0 : 0.0);
			const auto& p = img.pixels[i];
			const double a = p.a / 255.0 * cov;	 // 黒の上に重ねる
			out.pixels[i] = af2::Rgba8{ static_cast<uint8_t>(std::lround(p.r * a)), static_cast<uint8_t>(std::lround(p.g * a)),
										static_cast<uint8_t>(std::lround(p.b * a)), 255 };
		}
		char name[64];
		std::snprintf(name, sizeof(name), "_s%d.png", sec);
		if (!save_png((prefix + name).c_str(), out)) return false;
	}
	return true;
}

af2::ImageF alpha_of(const af2::ImageRgba8& img) {
	af2::ImageF alpha(img.width, img.height);
	for (size_t i = 0; i < img.pixels.size(); i++) alpha.pixels[i] = img.pixels[i].a / 255.0f;
	return alpha;
}

int cmd_arrival(int argc, char** argv) {
	if (argc < 4) return 2;
	auto arg = [&](int i, double def) { return argc > i ? std::atof(argv[i]) : def; };
	const double px = arg(4, 0.0), py = arg(5, 0.0), radius = arg(6, 4.0), border = arg(7, 100.0) / 100.0;
	const double speed = arg(8, 500.0), fps = arg(9, 30.0);
	const int seconds = static_cast<int>(arg(10, 3.0));
	const bool aa = arg(11, 1.0) != 0.0;
	af2::ImageRgba8 img;
	if (!load_png(argv[2], img)) return 1;

	af2::ImageF alpha = alpha_of(img), f, t;
	af2::speed_from_alpha(alpha, border, f);
	af2::Source s{ px + img.width * 0.5, py + img.height * 0.5, radius, 0.0 };
	const bool moved = af2::snap_to_opaque(alpha, s.x, s.y);
	const auto t0 = std::chrono::steady_clock::now();
	auto st = af2::fast_marching(f, { s }, t);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	std::printf("%dx%d 始点(%.1f,%.1f)%s 届いた %d px、Tの最大 %.1f、%.1f ms\n", img.width, img.height, s.x, s.y,
				moved ? "（透明なので動かした）" : "", st.known, st.t_max, ms);
	af2::SpeedTable table;
	table.build_constant(speed, fps, 1.0, static_cast<int>(fps * (seconds + 1)) + 1);
	return write_outputs(img, alpha, t, f, nullptr, argv[3], table, seconds, aa) ? 0 : 1;
}

// 点を複数：points は "x,y,半径,遅延;x,y,半径,遅延;…"
int cmd_arrival_points(int argc, char** argv) {
	if (argc < 5) return 2;
	auto arg = [&](int i, double def) { return argc > i ? std::atof(argv[i]) : def; };
	const double border = arg(5, 100.0) / 100.0, speed = arg(6, 500.0), fps = arg(7, 30.0);
	const int seconds = static_cast<int>(arg(8, 3.0));
	af2::ImageRgba8 img;
	if (!load_png(argv[2], img)) return 1;
	af2::ImageF alpha = alpha_of(img), f, t;
	af2::speed_from_alpha(alpha, border, f);
	af2::SpeedTable table;
	table.build_constant(speed, fps, 1.0, static_cast<int>(fps * (seconds + 1)) + 1);
	std::vector<af2::Source> sources;
	std::string spec = argv[4];
	size_t pos = 0;
	while (pos < spec.size()) {
		size_t end = spec.find(';', pos);
		if (end == std::string::npos) end = spec.size();
		double x = 0, y = 0, r = 4, delay = 0;
		std::sscanf(spec.substr(pos, end - pos).c_str(), "%lf,%lf,%lf,%lf", &x, &y, &r, &delay);
		af2::Source s{ x + img.width * 0.5, y + img.height * 0.5, r, table.t_at_sec(delay) };
		af2::snap_to_opaque(alpha, s.x, s.y);
		sources.push_back(s);
		pos = end + 1;
	}
	auto st = af2::fast_marching(f, sources, t);
	std::printf("%dx%d 点%d個 届いた %d px、Tの最大 %.1f\n", img.width, img.height, static_cast<int>(sources.size()), st.known, st.t_max);
	return write_outputs(img, alpha, t, f, nullptr, argv[3], table, seconds, true) ? 0 : 1;
}

// ノイズ始点：duration complexity scale contrast seed evolution border speed fps seconds
int cmd_arrival_noise(int argc, char** argv) {
	if (argc < 4) return 2;
	auto arg = [&](int i, double def) { return argc > i ? std::atof(argv[i]) : def; };
	af2::NoiseSeedParams np;
	np.duration = arg(4, 2.0);
	np.complexity = static_cast<int>(arg(5, 4.0));
	np.scale = arg(6, 200.0);
	np.contrast = arg(7, 100.0);
	np.seed = static_cast<uint32_t>(arg(8, 0.0));
	np.evolution = arg(9, 0.0);
	const double border = arg(10, 100.0) / 100.0, speed = arg(11, 200.0), fps = arg(12, 30.0);
	const int seconds = static_cast<int>(arg(13, 3.0));
	af2::ImageRgba8 img;
	if (!load_png(argv[2], img)) return 1;
	af2::ImageF alpha = alpha_of(img), f, t, init, strength;
	af2::speed_from_alpha(alpha, border, f);
	af2::SpeedTable table;
	table.build_constant(speed, fps, 1.0, static_cast<int>(fps * (seconds + 1)) + 1);
	af2::noise_seeds(alpha, np, [&](double sec) { return table.t_at_sec(sec); }, init, strength);
	auto st = af2::fast_marching(f, {}, t, &init);
	std::printf("%dx%d ノイズ始点 届いた %d px、Tの最大 %.1f\n", img.width, img.height, st.known, st.t_max);
	return write_outputs(img, alpha, t, f, &strength, argv[3], table, seconds, true) ? 0 : 1;
}

// S9 の始点と境界：pipeline を通して T と各秒を書き出す
//   mode：edge（a = 向き°）、outline、bright（a = 種類 1輝度/2赤/3緑/4青/5彩度、b = 持続時間秒）、
//         wall（a = しきい値%。暗い線を境界に。始点は中央の点）、mapimage（a = 種類。元画像の色を速度マップに。始点は中央の点）
int cmd_arrival_s9(int argc, char** argv) {
	if (argc < 5) return 2;
	auto arg = [&](int i, double def) { return argc > i ? std::atof(argv[i]) : def; };
	const std::string mode = argv[4];
	const double a = arg(5, 0.0), b = arg(6, 2.0), border = arg(7, 100.0) / 100.0, speed = arg(8, 200.0);
	const int seconds = static_cast<int>(arg(9, 3.0));
	af2::ImageRgba8 img;
	if (!load_png(argv[2], img)) return 1;
	af2::SpeedTable table;
	table.build_constant(speed, 30.0, 1.0, 30 * (seconds + 1) + 1);
	af2::ArrivalInput in;
	in.alpha = alpha_of(img);
	in.border = border;
	in.need_geom = false;
	in.sec_to_t = [&](double sec) { return table.t_at_sec(sec); };
	auto channel_img = [&](int ch) {
		af2::ImageF v(img.width, img.height);
		for (size_t i = 0; i < img.pixels.size(); i++) {
			const auto& p = img.pixels[i];
			v.pixels[i] = af2::channel_value(p.r, p.g, p.b, p.a, static_cast<af2::ColorChannel>(ch), false);
		}
		return v;
	};
	in.source = af2::SourceKind::Points;
	in.points.push_back(af2::Source{ img.width * 0.5, img.height * 0.5, 4.0, 0.0 });
	if (mode == "edge" || mode == "outline") {
		in.source = af2::SourceKind::Edge;
		in.edge_mode = mode == "edge" ? af2::EdgeMode::Direction : af2::EdgeMode::Outline;
		in.edge_angle = a;
	} else if (mode == "bright") {
		in.source = af2::SourceKind::Brightness;
		in.source_value = channel_img(static_cast<int>(a));
		in.value_duration = b;
	} else if (mode == "wall") {
		in.wall = af2::line_walls(in.alpha, channel_img(1), true, a / 100.0);
		in.bridge_auto = b > 0.0;	// b = 1 なら自動ブリッジ（区切られた所へ順に渡る）
		in.bridge_thickness = 3.0;
	} else if (mode == "mapimage") {
		in.map_image = channel_img(static_cast<int>(a));
		in.map_influence = 100.0;
	} else if (mode == "default") {
		// 新しく掛けた直後と同じ：真ん中の点1つ、自動ブリッジあり（プラグインと同じ流れを通す）
		in.bridge_auto = true;
		in.bridge_thickness = 3.0;
	} else if (mode == "outlinefirst") {
		// 輪郭を先に（S10）：a = 太さ px、b = 中の開始 %。始点は左寄りの点
		in.points[0].x = img.width * 0.15;
		in.outline_first = true;
		in.outline_width = a > 0.0 ? a : 6.0;
		in.outline_inner = b / 100.0;
	} else {
		return 2;
	}
	af2::ArrivalField field;
	af2::ArrivalOutput out;
	af2::compute_arrival(in, field, out, 4);
	af2::ImageF t(img.width, img.height), f(img.width, img.height), strength(img.width, img.height);
	for (size_t i = 0; i < img.pixels.size(); i++) {
		t.pixels[i] = af2::unpack_arrival_t(out.packed, i);
		f.pixels[i] = af2::half_to_float(out.packed.data[i * 4 + 2]);
		strength.pixels[i] = af2::half_to_float(out.packed.data[i * 4 + 3]) - 1.0f;
	}
	std::printf("%dx%d %s 届いた %d px、見えている所の T の最大 %.1f\n", img.width, img.height, mode.c_str(), out.fmm.known, out.visible.t_max);
	return write_outputs(img, in.alpha, t, f, &strength, argv[3], table, seconds, true) ? 0 : 1;
}

// 速度マップ：kinds は "border,flow,turb" のように並べる。<prefix>_map.png（白黒）と T・各秒
int cmd_arrival_map(int argc, char** argv) {
	if (argc < 5) return 2;
	auto arg = [&](int i, double def) { return argc > i ? std::atof(argv[i]) : def; };
	const std::string kinds = argv[4];
	const double influence = arg(5, 100.0);
	const int lines = static_cast<int>(arg(6, 4.0));
	const double px = arg(7, 0.0), py = arg(8, 0.0), speed = arg(9, 200.0), fps = arg(10, 30.0);
	const int seconds = static_cast<int>(arg(11, 3.0));
	af2::ImageRgba8 img;
	if (!load_png(argv[2], img)) return 1;
	af2::ImageF alpha = alpha_of(img), luma(img.width, img.height), f, t, m, map;
	for (size_t i = 0; i < img.pixels.size(); i++) {
		const auto& p = img.pixels[i];
		luma.pixels[i] = (0.299f * p.r + 0.587f * p.g + 0.114f * p.b) / 255.0f;
	}
	if (kinds.find("border") != std::string::npos) {
		af2::border_slow_map(alpha, af2::BorderSlowParams{}, map);
		af2::multiply_into(m, map);
	}
	if (kinds.find("edges") != std::string::npos) {
		af2::FlowParams fp;
		fp.outline = af2::Outline::Edges;
		fp.lines = lines;
		af2::flow_map(alpha, luma, fp, map);
		af2::multiply_into(m, map);
	} else if (kinds.find("flow") != std::string::npos) {
		af2::FlowParams fp;
		fp.lines = lines;
		af2::flow_map(alpha, luma, fp, map);
		af2::multiply_into(m, map);
	}
	if (kinds.find("turb") != std::string::npos) {
		af2::turbulence_map(img.width, img.height, af2::TurbulenceParams{}, map);
		af2::multiply_into(m, map);
	}
	af2::speed_from_alpha(alpha, 1.0, f);
	af2::apply_speed_map(f, m, influence);
	if (!m.empty()) {
		af2::ImageRgba8 out(img.width, img.height);
		for (size_t i = 0; i < m.pixels.size(); i++) {
			const auto v = static_cast<uint8_t>(std::lround(std::clamp(m.pixels[i], 0.0f, 1.0f) * 255.0f));
			out.pixels[i] = af2::Rgba8{ v, v, v, 255 };
		}
		if (!save_png((std::string(argv[3]) + "_map.png").c_str(), out)) return 1;
	}
	af2::Source s{ px + img.width * 0.5, py + img.height * 0.5, 4.0, 0.0 };
	af2::snap_to_opaque(alpha, s.x, s.y);
	auto st = af2::fast_marching(f, { s }, t);
	std::printf("%dx%d 速度マップ[%s] 影響度 %.0f%% 届いた %d px、Tの最大 %.1f\n", img.width, img.height, kinds.c_str(), influence, st.known,
				st.t_max);
	af2::SpeedTable table;
	table.build_constant(speed, fps, 1.0, static_cast<int>(fps * (seconds + 1)) + 1);
	return write_outputs(img, alpha, t, f, nullptr, argv[3], table, seconds, true) ? 0 : 1;
}

// 離れた筆画でできた文字のような図形（自作。3文字ぶん、筆画どうしは数px〜数十px離れている）
int cmd_gen_strokes(int argc, char** argv) {
	if (argc < 3) return 2;
	const int w = 600, h = 220;
	std::vector<af2::Segment> segs = {
		// 1文字目：縦の2画（左は少し曲げる）
		{ 60, 50, 55, 120 }, { 55, 120, 75, 165 }, { 135, 60, 150, 140 },
		// 2文字目：点3つと横長の画
		{ 255, 40, 265, 55 }, { 215, 90, 230, 100 }, { 300, 90, 315, 100 }, { 220, 140, 310, 160 },
		// 3文字目：横画と縦画（離れている）と点
		{ 390, 60, 520, 55 }, { 450, 85, 445, 175 }, { 500, 110, 520, 130 } };
	af2::ImageF a(w, h, 0.0f);
	af2::draw_segments(segs, 14.0, a);
	af2::ImageRgba8 img(w, h);
	for (size_t i = 0; i < a.pixels.size(); i++)
		img.pixels[i] = af2::Rgba8{ 240, 240, 240, static_cast<uint8_t>(std::lround(a.pixels[i] * 255.0f)) };
	return save_png(argv[2], img) ? 0 : 1;
}

// 境界の拡張・自動ブリッジ・線ブリッジを入れて、始点1つから解く
int cmd_arrival_bridge(int argc, char** argv) {
	if (argc < 4) return 2;
	auto arg = [&](int i, double def) { return argc > i ? std::atof(argv[i]) : def; };
	const double expand = arg(4, 0.0), max_distance = arg(5, 0.0), thickness = arg(6, 3.0), border = arg(7, 100.0) / 100.0;
	const double px = arg(8, 0.0), py = arg(9, 0.0), speed = arg(10, 200.0), fps = arg(11, 30.0);
	const int seconds = static_cast<int>(arg(12, 3.0));
	const bool use_auto = argc <= 13 || std::atoi(argv[13]) != 0;
	af2::ImageRgba8 img;
	if (!load_png(argv[2], img)) return 1;
	af2::ImageF alpha = alpha_of(img), f, t;
	af2::ImageF a = alpha;
	af2::expand_border(a, expand);
	af2::ImageF bridge(img.width, img.height, 0.0f);
	af2::AutoBridgeStats st{};
	if (use_auto) {
		std::vector<af2::Segment> segs;
		st = af2::auto_bridges(a, max_distance, segs);
		af2::draw_segments(segs, thickness, bridge);
	}
	// 境界とブリッジの確認表示と同じ見た目：形＝白、橋＝水色
	af2::ImageRgba8 view(img.width, img.height);
	for (size_t i = 0; i < a.pixels.size(); i++) {
		const float s = a.pixels[i], b = std::max(bridge.pixels[i] - s, 0.0f);
		const float r = s + b * 0.2f, g = s + b * 0.8f, bl = s + b;
		auto c = [](float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
		view.pixels[i] = af2::Rgba8{ c(r), c(g), c(bl), 255 };
	}
	if (!save_png((std::string(argv[3]) + "_bridge.png").c_str(), view)) return 1;
	af2::add_bridge(a, bridge);
	af2::speed_from_alpha(a, border, f);
	af2::Source s{ px + img.width * 0.5, py + img.height * 0.5, 4.0, 0.0 };
	af2::snap_to_opaque(a, s.x, s.y);
	auto fs = af2::fast_marching(f, { s }, t);
	int visible = 0, reached = 0;
	for (size_t i = 0; i < alpha.pixels.size(); i++) {
		if (alpha.pixels[i] < 0.5f) continue;
		visible++;
		if (t.pixels[i] != af2::kNever) reached++;
	}
	std::printf("%dx%d 拡張 %.1f 形 %d 橋 %d 届いた %d px（見えている所 %d / %d）Tの最大 %.1f\n", img.width, img.height, expand, st.components,
				st.bridges, fs.known, reached, visible, fs.t_max);
	af2::SpeedTable table;
	table.build_constant(speed, fps, 1.0, static_cast<int>(fps * (seconds + 1)) + 1);
	if (!write_outputs(img, alpha, t, f, nullptr, argv[3], table, seconds, true)) return 1;
	return reached == visible || !use_auto ? 0 : 3;
}

// 塗り1の見本の連番（シェーダーと同じ計算を CPU で。src/core/fill.cpp）
// mode：color / trail / order / fit / original。frames 枚を 0〜seconds 秒で等分して書く。黒の上に重ねる
int cmd_fill_seq(int argc, char** argv) {
	if (argc < 5) return 2;
	auto arg = [&](int i, double def) { return argc > i ? std::atof(argv[i]) : def; };
	const std::string mode = argv[4];
	const double px = arg(5, 0.0), py = arg(6, 0.0), speed = arg(7, 200.0), duration = arg(8, 1.0), edge_blur = arg(9, 0.0);
	const double seconds = arg(10, 3.0);
	const int frames = static_cast<int>(arg(11, 4.0));
	const double fps = 30.0;
	af2::ImageRgba8 img;
	if (!load_png(argv[2], img)) return 1;
	af2::ImageF alpha = alpha_of(img), f, t;
	std::vector<af2::Segment> segs;
	af2::ImageF reach = alpha, bridge(img.width, img.height, 0.0f);
	af2::auto_bridges(reach, 0.0, segs);
	af2::draw_segments(segs, 3.0, bridge);
	af2::add_bridge(reach, bridge);
	af2::speed_from_alpha(reach, 1.0, f);
	af2::Source src{ px + img.width * 0.5, py + img.height * 0.5, 4.0, 0.0 };
	af2::snap_to_opaque(reach, src.x, src.y);
	af2::fast_marching(f, { src }, t);
	af2::PackedArrival packed;
	af2::pack_arrival(t, f, packed);
	const float t_min = af2::visible_t_min(alpha, t), t_vis_max = af2::visible_t_max(alpha, t);
	af2::SpeedTable table;
	table.build_constant(speed, fps, 1.0, static_cast<int>(fps * (seconds + 1)) + 1);
	af2::SecTable sec;
	af2::build_sec_table([&](double tv) { return table.sec_at_t(tv); }, packed.scale, 1024, sec);
	// GPU に送るのと同じく、秒の表も16bit2つに分けて戻す
	for (auto& v : sec.sec) {
		uint16_t hi, lo;
		af2::split_half(v / sec.sec_scale, hi, lo);
		v = (af2::half_to_float(hi) + af2::half_to_float(lo) / af2::kLoScale) * sec.sec_scale;
	}
	// 赤 → 黄 → 水色（見やすい3色。AutoFillの色ではない）
	std::vector<float> lut;
	af2::build_gradient_lut({ { 0.0f, 1.0f, 0.2f, 0.1f, 1.0f }, { 0.5f, 1.0f, 0.9f, 0.2f, 1.0f }, { 1.0f, 0.2f, 0.8f, 1.0f, 1.0f } }, 256, lut);
	const af2::Mapping mapping = mode == "order" ? af2::Mapping::Order : mode == "fit" ? af2::Mapping::Fit : af2::Mapping::Trail;
	const bool gradient = mode == "trail" || mode == "order" || mode == "fit";
	for (int k = 0; k < frames; k++) {
		const double now = frames > 1 ? seconds * k / (frames - 1) : seconds;
		const float tn = static_cast<float>(table.t_at_sec(now));
		af2::ImageRgba8 out(img.width, img.height, af2::Rgba8{ 0, 0, 0, 255 });
		for (size_t i = 0; i < img.pixels.size(); i++) {
			const float tv = af2::unpack_arrival_t(packed, i);
			if (tv == af2::kNever) continue;
			const float fv = af2::half_to_float(packed.data[i * 4 + 2]);
			const float cov = af2::front_cover(tn, tv, fv, true, static_cast<float>(edge_blur));
			const auto& p = img.pixels[i];
			float r = p.r / 255.0f, g = p.g / 255.0f, b = p.b / 255.0f, a = 1.0f;
			if (mode == "color") {
				r = 1.0f;
				g = 0.6f;
				b = 0.1f;
			} else if (gradient) {
				const float u = af2::gradient_u(mapping, static_cast<float>(now), af2::sec_lookup(sec, tv), std::min(tn, t_vis_max), tv, t_min,
												static_cast<float>(duration));
				const size_t j = static_cast<size_t>(std::lround(u * 255.0f)) * 4;
				r = lut[j];
				g = lut[j + 1];
				b = lut[j + 2];
				a = lut[j + 3];
			}
			const float o = a * (p.a / 255.0f) * cov;
			auto c8 = [](float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
			out.pixels[i] = af2::Rgba8{ c8(r * o), c8(g * o), c8(b * o), 255 };
		}
		char name[64];
		std::snprintf(name, sizeof(name), "_f%d.png", k);
		if (!save_png((std::string(argv[3]) + name).c_str(), out)) return 1;
	}
	std::printf("%dx%d 塗り=%s 持続時間 %.2f 秒 Tの最小 %.1f 最大 %.1f\n", img.width, img.height, mode.c_str(), duration, t_min, t_vis_max);
	return 0;
}

// 複数の塗りを CPU で描く（render_ps・blur_ps・composite_ps と同じ流れ。ディスプレイスは除く）
struct CpuFill {
	int mode = 1;  // 0 = 元画像、1 = 単色、2 = グラデーション
	af2::Rgba color{ 1, 1, 1, 1 };
	std::vector<af2::GradientStop> gradient;
	af2::Mapping mapping = af2::Mapping::Trail;
	double duration = 1.0, start = 0.0, end = 0.0;
	int repeat = 1;
	double grow = 0.0, blur = 0.0;
	bool keep_shape = false;
	af2::Blend blend = af2::Blend::Normal;
	float opacity = 1.0f;
	double tip_px = 0.0;  // 先端の縁取りの見本：> 0 なら先端からこの幅（T の px）だけを描く
};

struct CpuScene {
	af2::ImageRgba8 img;
	af2::ImageF alpha, t, f, sd, ext;
	af2::Image<int16_t> gx, gy;
	af2::SpeedTable table;
	af2::SecTable sec;
	float t_min = 0, t_vis_max = 0;
};

bool make_scene(const char* path, double px, double py, double speed, CpuScene& sc) {
	if (!load_png(path, sc.img)) return false;
	sc.alpha = alpha_of(sc.img);
	std::vector<af2::Segment> segs;
	af2::ImageF reach = sc.alpha, bridge(sc.img.width, sc.img.height, 0.0f);
	af2::auto_bridges(reach, 0.0, segs);
	af2::draw_segments(segs, 3.0, bridge);
	af2::add_bridge(reach, bridge);
	af2::speed_from_alpha(reach, 1.0, sc.f);
	af2::Source src{ px + sc.img.width * 0.5, py + sc.img.height * 0.5, 4.0, 0.0 };
	af2::snap_to_opaque(reach, src.x, src.y);
	af2::fast_marching(sc.f, { src }, sc.t);
	sc.t_min = af2::visible_t_min(sc.alpha, sc.t);
	sc.t_vis_max = af2::visible_t_max(sc.alpha, sc.t);
	sc.table.build_constant(speed, 30.0, 1.0, 30 * 30);
	float t_scale = 1.0f;
	for (float v : sc.t.pixels)
		if (v != af2::kNever) t_scale = std::max(t_scale, v);
	af2::build_sec_table([&](double tv) { return sc.table.sec_at_t(tv); }, t_scale, 1024, sc.sec);
	af2::shape_geometry(sc.alpha, sc.sd, sc.gx, sc.gy);
	af2::extend_outside(sc.alpha, sc.t, sc.ext, &sc.sd, 64.0f);  // プラグインと同じく、拡大の距離（ここでは64px）までだけ延ばす
	return true;
}

af2::ImageRgba8 render_fills(const CpuScene& sc, double now_sec, const std::vector<CpuFill>& fills, bool under_input,
						   const af2::TipStyle* tip = nullptr) {
	const int w = sc.img.width, h = sc.img.height;
	const float t_now = static_cast<float>(sc.table.t_at_sec(now_sec));
	auto t_of_sec = [&](double sec) { return sec >= now_sec - 1e-9 ? static_cast<double>(t_now) : sc.table.t_at_sec(sec); };
	std::vector<af2::Rgba> acc(static_cast<size_t>(w) * h, af2::Rgba{ 0, 0, 0, 0 });
	std::vector<af2::Rgba> spill = acc;	 // 形の外に出る塗りだけの重ね（engine.cpp と同じ）
	for (const auto& fl : fills) {
		const auto bands = af2::make_bands(now_sec, fl.start, fl.end, fl.repeat, fl.duration, t_of_sec);
		std::vector<float> lut;
		af2::build_gradient_lut(fl.gradient, 256, lut);
		af2::ImageF ch[4] = { af2::ImageF(w, h, 0.0f), af2::ImageF(w, h, 0.0f), af2::ImageF(w, h, 0.0f), af2::ImageF(w, h, 0.0f) };
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				const size_t i = sc.alpha.index(x, y);
				// render_ps と同じ：形の中は不透明で描き、アルファは最後に掛ける
				const float sd = sc.sd.pixels[i];
				size_t is = i;
				float al = sc.alpha.pixels[i] > 0.0f ? 1.0f : 0.0f;
				float tv = sc.t.pixels[i], fv = sc.f.pixels[i];
				if (fl.grow > 0.0 && sd > 0.0f && !fl.keep_shape) {
					is = sc.alpha.index(std::clamp(x + sc.gx.pixels[i], 0, w - 1), std::clamp(y + sc.gy.pixels[i], 0, h - 1));
					tv = sc.ext.pixels[i];
					fv = 1.0f;
					al = std::clamp(static_cast<float>(fl.grow) - sd + 0.5f, 0.0f, 1.0f);
				} else if (fl.grow < 0.0) {
					al *= std::clamp(-sd + static_cast<float>(fl.grow) + 0.5f, 0.0f, 1.0f);
				}
				if (tv == af2::kNever || al <= 0.0f || sc.alpha.pixels[is] <= 0.0f) continue;
				float cov = af2::band_cover(tv, fv, static_cast<float>(fl.grow), bands, true, 0.0f, tip, x + 0.5f - w * 0.5f, y + 0.5f - h * 0.5f);
				if (cov <= 0.0f) continue;
				if (fl.tip_px > 0.0 && t_now < 1e29f) {
					cov *= std::clamp(tv - (t_now - static_cast<float>(fl.tip_px)) + 0.5f, 0.0f, 1.0f);
					if (cov <= 0.0f) continue;
				}
				af2::Rgba k = fl.color;
				const auto& p = sc.img.pixels[is];
				if (fl.mode == 0) k = af2::Rgba{ p.r / 255.0f, p.g / 255.0f, p.b / 255.0f, 1.0f };
				else if (fl.mode == 2) {
					const float u = af2::gradient_u(fl.mapping, static_cast<float>(now_sec), af2::sec_lookup(sc.sec, tv), std::min(t_now, sc.t_vis_max), tv,
													sc.t_min, static_cast<float>(fl.duration));
					const size_t j = static_cast<size_t>(std::lround(u * 255.0f)) * 4;
					k = af2::Rgba{ lut[j], lut[j + 1], lut[j + 2], lut[j + 3] };
				}
				const float a = k.a * al * cov;
				ch[0].pixels[i] = k.r * a;
				ch[1].pixels[i] = k.g * a;
				ch[2].pixels[i] = k.b * a;
				ch[3].pixels[i] = a;
			}
		}
		if (fl.blur > 0.0) {
			if (fl.keep_shape) {
				// 形の中だけで平均（blur_ps の形を保つと同じ考え方）
				af2::ImageF m(w, h, 0.0f);
				for (size_t i = 0; i < m.pixels.size(); i++) m.pixels[i] = sc.alpha.pixels[i] > 0.0f ? 1.0f : 0.0f;
				af2::ImageF mb = m;
				af2::blur(mb, fl.blur);
				for (auto& c : ch) {
					af2::blur(c, fl.blur);
					for (size_t i = 0; i < c.pixels.size(); i++) c.pixels[i] = m.pixels[i] > 0.0f && mb.pixels[i] > 1e-6f ? c.pixels[i] / mb.pixels[i] : 0.0f;
				}
			} else {
				for (auto& c : ch) af2::blur(c, fl.blur);
			}
		}
		const bool outside = !fl.keep_shape && (fl.grow > 0.0 || fl.blur > 0.0);
		for (size_t i = 0; i < acc.size(); i++) {
			const af2::Rgba layer{ ch[0].pixels[i], ch[1].pixels[i], ch[2].pixels[i], ch[3].pixels[i] };
			acc[i] = af2::blend(acc[i], layer, fl.blend, fl.opacity);
			if (outside || fl.blend == af2::Blend::Stencil) spill[i] = af2::blend(spill[i], outside ? layer : af2::Rgba{ 0, 0, 0, 0 }, fl.blend, fl.opacity);
		}
	}
	af2::ImageRgba8 out(w, h);
	auto c8 = [](float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
	for (size_t i = 0; i < acc.size(); i++) {
		af2::Rgba o = acc[i];
		// final_ps と同じ：縁のピクセルは、アルファの分が全部の塗り、残りが形の外に出る塗りだけ
		const float a0 = sc.alpha.pixels[i], a1 = 1.0f - a0;
		const af2::Rgba& e = spill[i];
		o = af2::Rgba{ o.r * a0 + e.r * a1, o.g * a0 + e.g * a1, o.b * a0 + e.b * a1, o.a * a0 + e.a * a1 };
		if (under_input) {
			const auto& p = sc.img.pixels[i];
			const float a = p.a / 255.0f;
			o = af2::blend(af2::Rgba{ p.r / 255.0f * a, p.g / 255.0f * a, p.b / 255.0f * a, a }, o, af2::Blend::Normal, 1.0f);
		}
		// 暗い灰色の上に重ねる（透明な所が分かるように）
		const float bg = 0.12f;
		out.pixels[i] = af2::Rgba8{ c8(o.r + bg * (1 - o.a)), c8(o.g + bg * (1 - o.a)), c8(o.b + bg * (1 - o.a)), 255 };
	}
	return out;
}

// 見本の連番：wave（波）、exit（退場）、grow（拡大縮小とぼかし）、blend（合成モード11種を1枚に並べる）
int cmd_fill_style(int argc, char** argv) {
	if (argc < 5) return 2;
	auto arg = [&](int i, double def) { return argc > i ? std::atof(argv[i]) : def; };
	const std::string kind = argv[4];
	const double px = arg(5, 0.0), py = arg(6, 0.0), speed = arg(7, 300.0);
	const int frames = static_cast<int>(arg(8, 5.0));
	const double seconds = arg(9, 4.0);
	CpuScene sc;
	if (!make_scene(argv[2], px, py, speed, sc)) return 1;
	const af2::Rgba white{ 1, 1, 1, 1 }, cyan{ 0.2f, 0.8f, 1.0f, 1 }, orange{ 1.0f, 0.55f, 0.1f, 1 };
	std::vector<CpuFill> fills;
	bool under = false;
	if (kind == "wave") {
		CpuFill a;
		a.color = white;
		CpuFill b;
		b.color = cyan;
		b.end = 25.0;
		b.repeat = 3;
		b.duration = 0.8;
		b.grow = 2.0;
		fills = { a, b };
	} else if (kind == "exit") {
		CpuFill a;
		a.mode = 0;
		CpuFill b;
		b.color = orange;
		b.start = 0.0;
		b.end = 40.0;
		b.duration = 1.0;
		CpuFill c;
		c.start = 100.0;
		c.duration = 1.5;
		c.blend = af2::Blend::Silhouette;
		fills = { a, b, c };
	} else if (kind == "grow") {
		CpuFill a;
		a.color = cyan;
		a.grow = 8.0;
		a.blur = 12.0;
		a.opacity = 0.6f;
		CpuFill b;
		b.color = white;
		b.grow = -2.0;
		fills = { a, b };
	} else if (kind == "layers") {
		// 緑の上に青を全部重ねる。縁に緑がにじまなければ成功（にじめば終了コード3）
		CpuFill a;
		a.color = af2::Rgba{ 0, 1, 0, 1 };
		CpuFill b;
		b.color = af2::Rgba{ 0, 0.2f, 1, 1 };
		auto img = render_fills(sc, 100.0, { a, b }, false);
		int leak = 0;
		for (const auto& p : img.pixels)
			if (p.g > 0.2f * 255 * (p.b / 255.0f) + 0.12f * 255 + 2) leak++;  // 背景の灰色と青の分を除いた緑
		save_png((std::string(argv[3]) + "_f0.png").c_str(), img);
		std::printf("縁ににじんだ画素 %d\n", leak);
		return leak == 0 ? 0 : 3;
	} else if (kind == "growgrad") {
		// グラデーション（フィット）の塗りを12px拡大。形の外もなめらかに広がる
		CpuFill a;
		a.mode = 2;
		a.gradient = { { 0.0f, 0.3f, 0.3f, 0.3f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f } };
		a.mapping = af2::Mapping::Fit;
		a.grow = 12.0;
		CpuFill b;
		b.color = af2::Rgba{ 0, 0.2f, 1, 1 };
		fills = { a, b };
	} else if (kind == "tip" || kind == "tipglow") {
		// 先端の縁取り（案）：元画像の塗りの先端に、幅 6px の色の線。tipglow は線をぼかして重ねる
		CpuFill a;
		a.mode = 0;
		CpuFill b;
		b.color = kind == "tip" ? orange : cyan;
		b.tip_px = kind == "tip" ? 6.0 : 4.0;
		if (kind == "tipglow") {
			CpuFill c = b;
			c.blur = 10.0;
			c.grow = 3.0;
			c.blend = af2::Blend::Add;
			fills = { a, c, b };
		} else {
			fills = { a, b };
		}
	} else if (kind == "dots" || kind == "dither" || kind == "lines") {
		// 先端の網点（S10）：幅 60px、大きさ 10px、45°。元画像の色で塗る
		af2::TipStyle tip;
		tip.width = 60.0f;
		tip.size = 10.0f;
		tip.pattern = kind == "dots" ? af2::TipPattern::Dots : kind == "dither" ? af2::TipPattern::Dither : af2::TipPattern::Lines;
		tip.size = kind == "dither" ? 4.0f : 10.0f;
		CpuFill a;
		a.mode = 0;
		for (int k = 0; k < frames; k++) {
			const double now = frames > 1 ? seconds * k / (frames - 1) : seconds;
			char name[64];
			std::snprintf(name, sizeof(name), "_f%d.png", k);
			if (!save_png((std::string(argv[3]) + name).c_str(), render_fills(sc, now, { a }, false, &tip))) return 1;
		}
		return 0;
	} else if (kind == "keep") {
		// 形を保つ：ぼかし16pxでも輪郭は残り、先端だけがぼける
		CpuFill a;
		a.color = af2::Rgba{ 1.0f, 0.55f, 0.1f, 1 };
		a.blur = 16.0;
		a.keep_shape = true;
		fills = { a };
	} else if (kind == "blend") {
		// 合成モードごとに、塗り1（グラデーション）の上に塗り2（灰色、拡大6px）を重ねる。1枚の画像に縦に並べる
		const int w = sc.img.width, h = sc.img.height;
		af2::ImageRgba8 sheet(w, h * 11);
		for (int m = 0; m <= 10; m++) {
			CpuFill a;
			a.mode = 2;
			a.gradient = { { 0.0f, 1.0f, 0.2f, 0.1f, 1.0f }, { 1.0f, 0.2f, 0.4f, 1.0f, 1.0f } };
			a.mapping = af2::Mapping::Fit;
			CpuFill b;
			b.color = af2::Rgba{ 0.6f, 0.6f, 0.6f, 1.0f };
			b.end = 50.0;
			b.duration = 1.0;
			b.grow = 6.0;
			b.blend = static_cast<af2::Blend>(m);
			auto img = render_fills(sc, seconds * 0.6, { a, b }, false);
			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++) sheet.at(x, y + m * h) = img.at(x, y);
		}
		return save_png((std::string(argv[3]) + "_modes.png").c_str(), sheet) ? 0 : 1;
	} else {
		return 2;
	}
	for (int k = 0; k < frames; k++) {
		const double now = frames > 1 ? seconds * k / (frames - 1) : seconds;
		char name[64];
		std::snprintf(name, sizeof(name), "_f%d.png", k);
		if (!save_png((std::string(argv[3]) + name).c_str(), render_fills(sc, now, fills, under))) return 1;
	}
	return 0;
}

void usage() {
	std::fprintf(stderr,
				 "使い方:\n"
				 "  af2cli bench <幅> <高さ> <text|full> [スレッド数] [回数] [計算解像度] [stroke|shard|trail|trailratio|turb]\n"
				 "  af2cli gen-circle <out.png> <size>\n"
				 "  af2cli alpha <in.png> <out.png>\n"
				 "  af2cli pad <in.png> <out.png> <margin>\n"
				 "  af2cli gen-square <out.png> <size>\n"
				 "  af2cli gen-maze <out.png> <cells> <cell_px> <seed>\n"
				 "  af2cli arrival <in.png> <out_prefix> [x y radius border speed fps seconds aa]\n"
				 "  af2cli arrival-points <in.png> <out_prefix> \"x,y,r,delay;...\" [border speed fps seconds]\n"
				 "  af2cli arrival-noise <in.png> <out_prefix> [duration complexity scale contrast seed evolution border speed fps seconds]\n"
				 "  af2cli arrival-map <in.png> <out_prefix> <border,flow|edges,turb> [influence lines x y speed fps seconds]\n"
				 "  af2cli arrival-s9 <in.png> <out_prefix> <default|edge|outline|bright|wall|mapimage|outlinefirst> [a b border%% speed seconds]\n"
				 "  af2cli gen-strokes <out.png>\n"
				 "  af2cli arrival-bridge <in.png> <out_prefix> [expand max_distance thickness border x y speed fps seconds auto]\n"
				 "  af2cli fill-seq <in.png> <out_prefix> <color|trail|order|fit|original> [x y speed duration edge_blur seconds frames]\n"
				 "  af2cli fill-style <in.png> <out_prefix> <wave|exit|grow|blend> [x y speed frames seconds]\n");
}

} // namespace


// S8：CPU の前処理の速さを測る。kind：text（離れた筆画の文字の形）か full（画面全体が不透明）
// 既定の設定に近い物（流れのマップ、自動の橋、点1つ、形の外を延ばす）で、threads 本と1本を比べる
af2::ImageF bench_shape(int w, int h, const std::string& kind) {
	af2::ImageF a(w, h, kind == "full" ? 1.0f : 0.0f);
	if (kind == "full") return a;
	// 筆画の並びを横に3回並べて、幅と高さに合わせる（元は 600×220 で3文字）
	const double sx = w / 1800.0, sy = h / 220.0;
	std::vector<af2::Segment> base = { { 60, 50, 55, 120 }, { 55, 120, 75, 165 }, { 135, 60, 150, 140 }, { 255, 40, 265, 55 },
		{ 215, 90, 230, 100 }, { 300, 90, 315, 100 }, { 220, 140, 310, 160 }, { 390, 60, 520, 55 }, { 450, 85, 445, 175 },
		{ 500, 110, 520, 130 } };
	std::vector<af2::Segment> segs;
	for (int k = 0; k < 3; k++)
		for (const auto& g : base) segs.push_back({ (g.x0 + 600 * k) * sx, g.y0 * sy, (g.x1 + 600 * k) * sx, g.y1 * sy });
	af2::draw_segments(segs, 14.0 * std::min(sx, sy), a);
	return a;
}

int cmd_bench(int argc, char** argv) {
	if (argc < 5) return 2;
	const int w = std::atoi(argv[2]), h = std::atoi(argv[3]);
	const std::string kind = argv[4];
	const int threads = argc > 5 ? std::atoi(argv[5]) : af2::default_threads();
	const int reps = argc > 6 ? std::max(std::atoi(argv[6]), 1) : 3;
	af2::ArrivalInput in;
	in.scale = argc > 7 ? std::atof(argv[7]) : 1.0;	 // 計算解像度
	in.alpha = bench_shape(w, h, kind);
	in.luma = in.alpha;
	in.border = 1.0;
	in.bridge_auto = true;
	in.bridge_thickness = 3.0;
	in.map_flow = true;
	in.map_influence = 100.0;
	in.source = af2::SourceKind::Points;
	in.points.push_back(af2::Source{ w * 0.5, h * 0.5, 0.0, 0.0 });
	in.extend_px = 32.0;
	// 追加機能5（S15）
	const std::string extra = argc > 8 ? argv[8] : "";
	in.stroke_on = extra == "stroke";
	if (extra == "shard") in.shard.size = 40.0;
	if (extra.rfind("trail", 0) == 0 || extra == "turb") in.trail_ratio = extra == "trailratio";
	const int frames = 120;
	if (extra.rfind("trail", 0) == 0) {
		af2::Trail track;
		for (int f = 0; f < frames; f++) {
			const double u = f / (frames - 1.0);
			track.push_back(af2::TrailPoint{ w * u, h * (0.5 + 0.3 * std::sin(u * 12.0)), 0.0, in.trail_ratio ? 0.0 : u * w, in.trail_ratio ? u : 0.0 });
		}
		in.trails.push_back(af2::connect_trail(track));
	}
	if (extra == "turb") {
		in.map_turbulence = true;
		for (int f = 0; f < frames; f++) {
			af2::TurbulenceFrame q;
			q.t = f * w / 60.0;
			q.params = in.turbulence;
			q.params.evolution = f * 2.0;
			in.turbulence_frames.push_back(q);
		}
	}
	for (int th : { 1, threads }) {
		std::vector<double> totals, moves;
		af2::ArrivalField field;
		af2::ArrivalOutput out;
		for (int r = 0; r < reps; r++) {
			const auto t0 = std::chrono::steady_clock::now();
			af2::compute_arrival(in, field, out, th);
			totals.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
		}
		// 点だけ動かしたとき（途中の結果を使い回す）
		af2::ArrivalInput moved = in;
		af2::ArrivalOutput out2;
		for (int r = 0; r < reps; r++) {
			moved.points[0].x = w * (0.3 + 0.1 * r);
			for (auto& track : moved.trails) track[0].x += 1.0;
			const auto t0 = std::chrono::steady_clock::now();
			af2::compute_from_field(moved, field, out2, th);
			moves.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
		}
		std::sort(totals.begin(), totals.end());
		std::sort(moves.begin(), moves.end());
		std::printf("%dx%d %s scale=%.2f threads=%d: %.1f ms, point move %.1f ms (median of %d)\n ", w, h, kind.c_str(), in.scale, th, totals[totals.size() / 2],
					moves[moves.size() / 2], reps);
		for (const auto& [name, ms] : field.timings) std::printf(" %s=%.1f", name.c_str(), ms);
		for (const auto& [name, ms] : out.timings) std::printf(" %s=%.1f", name.c_str(), ms);
		std::printf("\n  cache %.1f MB, reached %d px\n", (af2::field_bytes(field) + af2::arrival_bytes(out)) / 1048576.0, out.fmm.known);
		if (th == threads) break;
	}
	return 0;
}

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
	else if (cmd == "gen-square") rc = cmd_gen_square(argc, argv);
	else if (cmd == "gen-maze") rc = cmd_gen_maze(argc, argv);
	else if (cmd == "arrival") rc = cmd_arrival(argc, argv);
	else if (cmd == "arrival-points") rc = cmd_arrival_points(argc, argv);
	else if (cmd == "arrival-noise") rc = cmd_arrival_noise(argc, argv);
	else if (cmd == "arrival-map") rc = cmd_arrival_map(argc, argv);
	else if (cmd == "arrival-s9") rc = cmd_arrival_s9(argc, argv);
	else if (cmd == "gen-strokes") rc = cmd_gen_strokes(argc, argv);
	else if (cmd == "arrival-bridge") rc = cmd_arrival_bridge(argc, argv);
	else if (cmd == "fill-seq") rc = cmd_fill_seq(argc, argv);
	else if (cmd == "fill-style") rc = cmd_fill_style(argc, argv);
	else if (cmd == "bench") rc = cmd_bench(argc, argv);
	if (rc == 2) usage();
	return rc;
}
