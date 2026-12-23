#include "layers.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <vector>

#include "core/color_channel.h"
#include "core/hash.h"
#include "core/parallel.h"
#include "items.h"
#include "log.h"

namespace af2 {

namespace {

// 画像の px（中心から）→ シーンの px（中心から）：(m0 m1; m2 m3) × (位置 − 中心) ＋ (x, y)
struct ObjectPose {
	double m[4] = { 1, 0, 0, 1 };
	double x = 0, y = 0, cx = 0, cy = 0;
};

// 画像出力の X・Y・拡大率・Z軸の回転・中心から求める。X軸・Y軸の回転、Z、カメラ制御は入れない（docs/05 #45）
// object：nullptr なら今のオブジェクト（フィルタの相対設定も足す）
bool object_pose(FILTER_PROC_VIDEO* v, OBJECT_HANDLE object, ObjectPose& out) {
	OBJECT_IMAGE_PARAM p{};
	if (!v->get_output_image_param || !v->get_output_image_param(object, 0.0, &p, static_cast<int>(sizeof(p)))) return false;
	double rz = p.rz, sx = p.sx, sy = p.sy;
	out.x = p.x;
	out.y = p.y;
	out.cx = p.cx;
	out.cy = p.cy;
	if (!object && v->param) {
		out.x += v->param->x;
		out.y += v->param->y;
		rz += v->param->rz;
		sx *= v->param->sx;
		sy *= v->param->sy;
		out.cx += v->param->cx;
		out.cy += v->param->cy;
	}
	const double a = rz * 3.14159265358979323846 / 180.0, co = std::cos(a), si = std::sin(a);
	const double m[4] = { co * sx, -si * sy, si * sx, co * sy };
	std::copy(m, m + 4, out.m);
	return true;
}

} // namespace

bool layer_placement(FILTER_PROC_VIDEO* v, EffectData* d, int layer, Placement& out) {
	out = Placement{};
	auto fail = [&](const wchar_t* why) {
		if (d->place_state != 1) log::warn(L"別レイヤーの位置：%ls。中心を合わせて置く", why);
		d->place_state = 1;
		return false;
	};
	ObjectPose own, other;
	// フィルタオブジェクトは画面そのもの（動かない）
	if (!v->object->is_filter_object() && !object_pose(v, nullptr, own)) return fail(L"このオブジェクトの位置を読めない");
	const OBJECT_HANDLE object = v->get_image_object ? v->get_image_object(layer - 1, 0.0) : nullptr;  // 0始まりと見なす（docs/05 #52）
	if (!object || !object_pose(v, object, other)) return fail(L"相手のレイヤーの位置を読めない");
	const double det = other.m[0] * other.m[3] - other.m[1] * other.m[2];
	if (!(std::abs(det) > 1e-9)) return fail(L"相手のレイヤーの大きさが0");
	const double inv[4] = { other.m[3] / det, -other.m[1] / det, -other.m[2] / det, other.m[0] / det };
	auto mul = [&](double x, double y, int row) { return inv[row * 2] * x + inv[row * 2 + 1] * y; };
	// 相手の px = 相手の行列の逆 × (自分の行列 × (位置 − 自分の中心) ＋ 自分の位置 − 相手の位置) ＋ 相手の中心
	const double sx = own.x - other.x - (own.m[0] * own.cx + own.m[1] * own.cy), sy = own.y - other.y - (own.m[2] * own.cx + own.m[3] * own.cy);
	const double value[6] = { mul(own.m[0], own.m[2], 0), mul(own.m[1], own.m[3], 0), mul(own.m[0], own.m[2], 1), mul(own.m[1], own.m[3], 1),
							  mul(sx, sy, 0) + other.cx, mul(sx, sy, 1) + other.cy };
	// 細かい誤差で毎フレーム計算し直さないように、そろえる
	double tidy[6];
	for (int i = 0; i < 6; i++) tidy[i] = std::round(value[i] * (i < 4 ? 65536.0 : 256.0)) / (i < 4 ? 65536.0 : 256.0);
	std::copy(tidy, tidy + 4, out.m);
	out.x = tidy[4];
	out.y = tidy[5];
	out.on = true;
	if (d->place_state != 2) {
		log::info(L"別レイヤーの位置：レイヤー%d に合わせた（ずれ %.1f, %.1f、行列 %.3f %.3f %.3f %.3f）", layer, out.x, out.y, out.m[0], out.m[1], out.m[2], out.m[3]);
		d->place_state = 2;
	}
	return true;
}

int placement_samples(const Placement& p) {
	const double scale = std::max(std::hypot(p.m[0], p.m[2]), std::hypot(p.m[1], p.m[3]));
	return std::clamp(static_cast<int>(std::ceil(scale - 0.05)), 1, 4);
}

ImageF place_value(const ImageF& value, const Placement& p, int w, int h, float outside) {
	ImageF out(w, h, 0.0f);
	const int n = placement_samples(p);
	const double cx = w * 0.5, cy = h * 0.5, lx = value.width * 0.5 + p.x, ly = value.height * 0.5 + p.y;
	auto read = [&](int x, int y) { return value.inside(x, y) ? value.at(x, y) : outside; };
	parallel_for(h, threads_for_pixels(static_cast<long long>(w) * h), [&](int y0, int y1) {
		for (int y = y0; y < y1; y++) {
			for (int x = 0; x < w; x++) {
				float sum = 0.0f;
				for (int j = 0; j < n; j++) {
					for (int i = 0; i < n; i++) {
						const double px = x + (i + 0.5) / n - cx, py = y + (j + 0.5) / n - cy;
						const double sx = p.m[0] * px + p.m[1] * py + lx - 0.5, sy = p.m[2] * px + p.m[3] * py + ly - 0.5;
						const int ax = static_cast<int>(std::floor(sx + 1e-3)), ay = static_cast<int>(std::floor(sy + 1e-3));
						float fx = static_cast<float>(std::clamp(sx - ax, 0.0, 1.0)), fy = static_cast<float>(std::clamp(sy - ay, 0.0, 1.0));
						if (fx < 2e-3f) fx = 0.0f;
						if (fy < 2e-3f) fy = 0.0f;
						const float top = read(ax, ay) + (read(ax + 1, ay) - read(ax, ay)) * fx;
						const float bottom = read(ax, ay + 1) + (read(ax + 1, ay + 1) - read(ax, ay + 1)) * fx;
						sum += top + (bottom - top) * fy;
					}
				}
				out.at(x, y) = sum / static_cast<float>(n * n);
			}
		}
	});
	return out;
}

bool read_layer(FILTER_PROC_VIDEO* v, EffectData* d, int purpose, int layer, int channel, const Placement& place, ImageF& value, uint64_t& hash) {
	static const wchar_t* const kLabels[3] = { L"レイヤー始点", L"速度マップのレイヤー", L"ブリッジのレイヤー" };
	static const LPCWSTR kResources[3] = { L"resource:af2_layer_src", L"resource:af2_layer_map", L"resource:af2_layer_bridge" };
	const wchar_t* label = kLabels[purpose];
	wchar_t name[32];
	std::swprintf(name, 32, L"layer:%d", layer - 1);
	const LPCWSTR kRes = kResources[purpose];
	int lw = 0, lh = 0;
	bool ok = v->copy_image_resource(kRes, name) && v->get_image_resource_size(kRes, &lw, &lh) && lw > 0 && lh > 0;
	std::vector<PIXEL_RGBA> px;
	if (ok) {
		px.resize(static_cast<size_t>(lw) * static_cast<size_t>(lh));
		ok = v->get_image_resource_data(kRes, px.data(), lw, lh, lw * 4, OUTPUT_PIXEL_FORMAT::RGBA);
	}
	v->release_image_resource(kRes);
	// レイヤー番号の基準は未確認（docs/05 #12）。読めたかどうかと大きさを、変わったときだけログに出す
	const int state = ok ? lw * 100000 + lh : -1;
	if (d->last_layer[purpose] != layer || d->last_layer_state[purpose] != state) {
		d->last_layer[purpose] = layer;
		d->last_layer_state[purpose] = state;
		if (ok) log::info(L"%ls：レイヤー%d（\"%ls\"）を読んだ（%dx%d）", label, layer, name, lw, lh);
		else log::warn(L"%ls：レイヤー%d（\"%ls\"）を読めない", label, layer, name);
	}
	if (!ok) return false;
	value = ImageF(lw, lh);
	for (size_t i = 0; i < px.size(); i++) {
		const auto& p = px[i];
		value.pixels[i] = channel_value(p.r, p.g, p.b, p.a, static_cast<ColorChannel>(channel), true);
	}
	hash = hash_bytes(px.data(), px.size() * sizeof(PIXEL_RGBA), static_cast<uint64_t>(channel));
	if (place.on) {
		const double pose[6] = { place.m[0], place.m[1], place.m[2], place.m[3], place.x, place.y };
		hash = hash_bytes(pose, sizeof(pose), hash);
	}
	return true;
}

void SwitchImage::overhang(int w, int h, int& x, int& y) const {
	x = y = 0;
	const double det = place.m[0] * place.m[3] - place.m[1] * place.m[2];
	if (!on || !(std::abs(det) > 1e-9)) return;
	double half_x = 0.0, half_y = 0.0;
	for (int k = 0; k < 4; k++) {
		// 次の絵の角を、この画像の px に直す
		const double qx = (k & 1 ? 0.5 : -0.5) * width - place.x, qy = (k & 2 ? 0.5 : -0.5) * height - place.y;
		half_x = std::max(half_x, std::abs(place.m[3] * qx - place.m[1] * qy) / std::abs(det));
		half_y = std::max(half_y, std::abs(-place.m[2] * qx + place.m[0] * qy) / std::abs(det));
	}
	x = std::max(static_cast<int>(std::ceil(half_x - w * 0.5 - 1e-3)), 0);
	y = std::max(static_cast<int>(std::ceil(half_y - h * 0.5 - 1e-3)), 0);
}

SwitchImage read_switch_layer(FILTER_PROC_VIDEO* v, EffectData* d, int layer, int place_mode) {
	SwitchImage out;
	if (layer <= 0) return out;
	wchar_t name[32];
	std::swprintf(name, 32, L"layer:%d", layer - 1);  // 0始まり（docs/05 #12）
	out.on = v->copy_image_resource(kNextRaw, name);
	if (out.on && !(v->get_image_resource_size(kNextRaw, &out.width, &out.height) && out.width > 0 && out.height > 0)) {
		v->release_image_resource(kNextRaw);
		out.on = false;
	}
	if (out.on && place_mode == ui::kPlaceScreen) layer_placement(v, d, layer, out.place);
	const int state = out.on ? layer : -layer;
	if (d->switch_state != state) {
		d->switch_state = state;
		if (out.on) log::info(L"絵の切りかえ：レイヤー%d（\"%ls\"）を読んだ（%dx%d）", layer, name, out.width, out.height);
		else log::warn(L"絵の切りかえ：レイヤー%d（\"%ls\"）を読めない", layer, name);
	}
	return out;
}

bool copy_backdrop(FILTER_PROC_VIDEO* v, EffectData* d, LPCWSTR name, Backdrop& out) {
	auto fail = [&](const wchar_t* why) {
		if (d->backdrop_state != 1) log::warn(L"液体の屈折：%ls。後ろは曲げずに、透かすだけにする", why);
		d->backdrop_state = 1;
		return false;
	};
	if (v->object->is_filter_object()) return fail(L"フィルタオブジェクトでは後ろの画面が無い");
	ObjectPose p;
	if (!object_pose(v, nullptr, p)) return fail(L"オブジェクトの位置を読めない");
	if (!v->copy_image_resource(name, L"framebuffer")) return fail(L"後ろの画面を写せない");
	int bw = 0, bh = 0;
	if (!v->get_image_resource_size(name, &bw, &bh) || bw <= 0 || bh <= 0 || !v->scene || v->scene->width <= 0 || v->scene->height <= 0) {
		v->release_image_resource(name);
		return fail(L"後ろの画面の大きさを読めない");
	}
	const double kx = static_cast<double>(bw) / v->scene->width, ky = static_cast<double>(bh) / v->scene->height;
	const double m[4] = { p.m[0] * kx, p.m[1] * kx, p.m[2] * ky, p.m[3] * ky };
	for (int i = 0; i < 4; i++) out.matrix[i] = static_cast<float>(m[i]);
	out.pos[0] = static_cast<float>(bw * 0.5 + p.x * kx - (m[0] * p.cx + m[1] * p.cy));
	out.pos[1] = static_cast<float>(bh * 0.5 + p.y * ky - (m[2] * p.cx + m[3] * p.cy));
	if (d->backdrop_state != 2) {
		log::info(L"液体の屈折：後ろの画面を読んだ（%d×%d、シーン %d×%d、位置 %.1f, %.1f、行列 %.3f %.3f %.3f %.3f、中心 %.1f, %.1f、グループ=%ls カメラ=%ls）",
				  bw, bh, v->scene->width, v->scene->height, p.x, p.y, p.m[0], p.m[1], p.m[2], p.m[3], p.cx, p.cy,
				  v->object->is_group_target() ? L"はい" : L"いいえ", v->object->is_camera_target() ? L"はい" : L"いいえ");
		d->backdrop_state = 2;
	}
	return true;
}

} // namespace af2
