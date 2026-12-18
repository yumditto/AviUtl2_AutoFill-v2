#include "diag.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include "core/float_pack.h"
#include "items.h"
#include "log.h"
#include "shaders/diag_probe_ps.h"

using Microsoft::WRL::ComPtr;

namespace af2::diag {

namespace {

const wchar_t* format_name(DXGI_FORMAT f) {
	switch (f) {
	case DXGI_FORMAT_R32G32B32A32_FLOAT: return L"R32G32B32A32_FLOAT";
	case DXGI_FORMAT_R16G16B16A16_FLOAT: return L"R16G16B16A16_FLOAT";
	case DXGI_FORMAT_R16G16B16A16_UNORM: return L"R16G16B16A16_UNORM";
	case DXGI_FORMAT_R16G16B16A16_SNORM: return L"R16G16B16A16_SNORM";
	case DXGI_FORMAT_R8G8B8A8_UNORM: return L"R8G8B8A8_UNORM";
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return L"R8G8B8A8_UNORM_SRGB";
	case DXGI_FORMAT_B8G8R8A8_UNORM: return L"B8G8R8A8_UNORM";
	case DXGI_FORMAT_R32_FLOAT: return L"R32_FLOAT";
	default: return L"(その他)";
	}
}

void log_texture(const wchar_t* label, ID3D11Texture2D* tex) {
	if (!tex) {
		log::info(L"[AutoFill2][診断] %ls：テクスチャを取得できない", label);
		return;
	}
	D3D11_TEXTURE2D_DESC d{};
	tex->GetDesc(&d);
	log::info(L"[AutoFill2][診断] %ls：形式=%d %ls 大きさ=%ux%u 用途=%d Bind=0x%x", label, static_cast<int>(d.Format),
			  format_name(d.Format), d.Width, d.Height, static_cast<int>(d.Usage), d.BindFlags);
}

// 案A：float32 を RGBA8 に詰めてアップロードし、シェーダーから見た値を読み戻す
void test_pack_rgba8(FILTER_PROC_VIDEO* v) {
	constexpr int N = 256;
	constexpr int kFloatCount = N - 2;
	std::vector<PIXEL_RGBA> in(N);
	std::vector<float> values(kFloatCount);
	const float fixed[] = { 0.0f, 1.0f, 0.5f, 1e-3f, 3.14159265f, 1000.25f, 65504.0f, 1e6f, 123456.789f, 2.0f, 7.0f, 0.1f };
	uint32_t x = 2463534242u;
	for (int i = 0; i < kFloatCount; i++) {
		float f;
		if (i < static_cast<int>(sizeof(fixed) / sizeof(fixed[0]))) {
			f = fixed[i];
		} else {
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			f = static_cast<float>(x % 2000000u) * 0.37f;  // 0〜74万の正の値
		}
		values[i] = f;
		auto p = pack_float(f);
		in[i] = PIXEL_RGBA(p.r, p.g, p.b, p.a);
	}
	in[N - 2] = PIXEL_RGBA(200, 100, 50, 128);	// 半透明
	in[N - 1] = PIXEL_RGBA(10, 20, 30, 0);		// 透明

	const LPCWSTR kIn = L"resource:af2_diag_in";
	const LPCWSTR kOut = L"resource:af2_diag_out";
	if (!v->set_image_resource_data(kIn, in.data(), N, 1, N * 4, INPUT_PIXEL_FORMAT::RGBA)) {
		log::info(L"[AutoFill2][診断] 案A：set_image_resource_data(RGBA) が失敗");
		return;
	}
	log_texture(L"RGBAで作ったリソース", v->get_image_resource_texture2d(kIn));
	v->create_image_resource(kOut, nullptr, N, 2);
	LPCWSTR res[] = { kIn };
	if (!v->exec_pixelshader_data(g_diag_probe_ps, static_cast<int>(sizeof(g_diag_probe_ps)), kOut, res, 1, nullptr, 0, nullptr,
								  nullptr)) {
		log::info(L"[AutoFill2][診断] 案A：シェーダーの実行に失敗");
		return;
	}
	std::vector<PIXEL_RGBA> out(N * 2);
	if (!v->get_image_resource_data(kOut, out.data(), N, 2, N * 4, OUTPUT_PIXEL_FORMAT::RGBA)) {
		log::info(L"[AutoFill2][診断] 案A：読み戻しに失敗");
		return;
	}
	auto seen = [&](int i) { return PIXEL_RGBA(out[i].r, out[i].g, out[i].b, out[N + i].r); };
	int match = 0;
	int first_bad = -1;
	for (int i = 0; i < kFloatCount; i++) {
		auto s = seen(i);
		if (s.r == in[i].r && s.g == in[i].g && s.b == in[i].b && s.a == in[i].a) {
			match++;
		} else if (first_bad < 0) {
			first_bad = i;
		}
	}
	log::info(L"[AutoFill2][診断] 案A（float32→RGBA8の4バイト）：一致 %d / %d", match, kFloatCount);
	if (first_bad >= 0) {
		auto s = seen(first_bad);
		Rgba8 sb{ s.r, s.g, s.b, s.a };
		log::info(L"[AutoFill2][診断]   最初の不一致 #%d：送った(%d,%d,%d,%d)=%g 見えた(%d,%d,%d,%d)=%g", first_bad, in[first_bad].r,
				  in[first_bad].g, in[first_bad].b, in[first_bad].a, values[first_bad], s.r, s.g, s.b, s.a, unpack_float(sb));
	}
	auto h = seen(N - 2);
	log::info(L"[AutoFill2][診断] 半透明(200,100,50,128)を送る → シェーダーでは(%d,%d,%d,%d)（RGBが半分なら、送るときに乗算済みへ変換されている）",
			  h.r, h.g, h.b, h.a);
	auto z = seen(N - 1);
	log::info(L"[AutoFill2][診断] 透明(10,20,30,0)を送る → シェーダーでは(%d,%d,%d,%d)", z.r, z.g, z.b, z.a);
	v->release_image_resource(kIn);
	v->release_image_resource(kOut);
}

// 16bit（PA64）で送った値が、そのまま読み戻せるか（Fなどを16bitで渡せるかの参考）
void test_pa64(FILTER_PROC_VIDEO* v) {
	constexpr int N = 256;
	std::vector<uint16_t> in(N * 4);
	for (int i = 0; i < N; i++) {
		in[i * 4 + 0] = static_cast<uint16_t>(i * 257 + (i % 7));
		in[i * 4 + 1] = static_cast<uint16_t>(65535 - i * 131);
		in[i * 4 + 2] = static_cast<uint16_t>((i * 4099) & 0xffff);
		in[i * 4 + 3] = 65535;
	}
	const LPCWSTR kIn = L"resource:af2_diag_in16";
	const LPCWSTR kOut = L"resource:af2_diag_out16";
	if (!v->set_image_resource_data(kIn, in.data(), N, 1, N * 8, INPUT_PIXEL_FORMAT::PA64)) {
		log::info(L"[AutoFill2][診断] 16bit：set_image_resource_data(PA64) が失敗");
		return;
	}
	log_texture(L"PA64で作ったリソース", v->get_image_resource_texture2d(kIn));
	v->create_image_resource(kOut, nullptr, N, 2);
	LPCWSTR res[] = { kIn };
	if (!v->exec_pixelshader_data(g_diag_probe_ps, static_cast<int>(sizeof(g_diag_probe_ps)), kOut, res, 1, nullptr, 0, nullptr,
								  nullptr)) {
		log::info(L"[AutoFill2][診断] 16bit：シェーダーの実行に失敗");
		return;
	}
	std::vector<uint16_t> out(N * 2 * 4);
	if (!v->get_image_resource_data(kOut, out.data(), N, 2, N * 8, OUTPUT_PIXEL_FORMAT::PA64)) {
		log::info(L"[AutoFill2][診断] 16bit：読み戻しに失敗");
		return;
	}
	int exact = 0;
	int max_err = 0;
	for (int i = 0; i < N; i++) {
		bool ok = true;
		for (int c = 0; c < 3; c++) {
			int err = std::abs(static_cast<int>(out[i * 4 + c]) - static_cast<int>(in[i * 4 + c]));
			if (err > max_err) max_err = err;
			if (err != 0) ok = false;
		}
		if (ok) exact++;
	}
	log::info(L"[AutoFill2][診断] 16bit（PA64）：完全一致 %d / %d、最大の誤差 %d / 65535", exact, N, max_err);
	v->release_image_resource(kIn);
	v->release_image_resource(kOut);
}

// 案B：ホストのデバイスで R32_FLOAT のテクスチャを作れるか
void test_device_r32f(FILTER_PROC_VIDEO* v) {
	auto* tex = v->get_image_texture2d();
	if (!tex) {
		log::info(L"[AutoFill2][診断] 案B：オブジェクトのテクスチャを取得できない");
		return;
	}
	ComPtr<ID3D11Device> device;
	tex->GetDevice(&device);
	if (!device) {
		log::info(L"[AutoFill2][診断] 案B：デバイスを取得できない");
		return;
	}
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = 256;
	desc.Height = 256;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R32_FLOAT;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	ComPtr<ID3D11Texture2D> t32;
	HRESULT hr = device->CreateTexture2D(&desc, nullptr, &t32);
	log::info(L"[AutoFill2][診断] 案B（R32_FLOATの自前テクスチャ）：%ls hr=0x%08x 機能レベル=0x%x", SUCCEEDED(hr) ? L"作成できた" : L"作成できない",
			  static_cast<unsigned>(hr), static_cast<unsigned>(device->GetFeatureLevel()));
}

// set_image_data / get_image_data の乗算済みの扱い（未確認事項2）
// オブジェクトを一時的に2x1にするので、先に退避して最後に戻す
void test_object_io(FILTER_PROC_VIDEO* v) {
	const int w = v->object->width;
	const int h = v->object->height;
	const LPCWSTR kBak = L"resource:af2_diag_bak";
	const LPCWSTR kOut = L"resource:af2_diag_obj";
	if (!v->copy_image_resource(kBak, L"object")) {
		log::info(L"[AutoFill2][診断] 入出力：退避に失敗したので省略");
		return;
	}
	PIXEL_RGBA px[2] = { PIXEL_RGBA(200, 100, 50, 128), PIXEL_RGBA(255, 255, 255, 255) };
	v->set_image_data(px, 2, 1);
	v->create_image_resource(kOut, nullptr, 2, 2);
	LPCWSTR res[] = { L"object" };
	PIXEL_RGBA out[4] = {};
	bool shader_ok = v->exec_pixelshader_data(g_diag_probe_ps, static_cast<int>(sizeof(g_diag_probe_ps)), kOut, res, 1, nullptr, 0,
											  nullptr, nullptr) &&
					 v->get_image_resource_data(kOut, out, 2, 2, 2 * 4, OUTPUT_PIXEL_FORMAT::RGBA);
	PIXEL_RGBA back[2] = {};
	v->get_image_data(back);
	if (shader_ok) {
		log::info(L"[AutoFill2][診断] set_image_data に(200,100,50,128) → シェーダーでは(%d,%d,%d,%d)", out[0].r, out[0].g, out[0].b,
				  out[2].r);
	} else {
		log::info(L"[AutoFill2][診断] set_image_data：シェーダーでの確認に失敗");
	}
	log::info(L"[AutoFill2][診断] get_image_data で読み戻すと(%d,%d,%d,%d)", back[0].r, back[0].g, back[0].b, back[0].a);

	bool restored = v->copy_image_resource(L"object", kBak);
	int rw = 0, rh = 0;
	v->get_image_resource_size(L"object", &rw, &rh);
	if (!restored || rw != w || rh != h) {
		log::warn(L"[AutoFill2][診断] オブジェクトを元に戻せなかった（%dx%d → %dx%d）。この1フレームだけ表示が崩れる", w, h, rw, rh);
	}
	v->release_image_resource(kBak);
	v->release_image_resource(kOut);
}

void run(FILTER_PROC_VIDEO* v) {
	log::info(L"[AutoFill2][診断] 開始（S0の診断ビルド。docs/05_未確認事項.md の1・2を確かめる）");
	log_texture(L"オブジェクトの画像", v->get_image_texture2d());
	test_pack_rgba8(v);
	test_pa64(v);
	test_device_r32f(v);
	test_object_io(v);
	log::info(L"[AutoFill2][診断] 終了");
}

} // namespace

void run_once(FILTER_PROC_VIDEO* video) {
	static std::once_flag once;
	std::call_once(once, [video] {
		log::info(L"[AutoFill2] 本体のバージョン番号=%lu（InitializePlugin で受け取った値）、設定項目=%d個",
				  static_cast<unsigned long>(g_host_version), ui::item_count());
		run(video);
	});
}

void log_object_once(FILTER_PROC_VIDEO* video, bool* logged_flag) {
	if (!logged_flag || *logged_flag) return;
	*logged_flag = true;
	const auto* o = video->object;
	const auto* s = video->scene;
	log::info(L"[AutoFill2] オブジェクト：大きさ=%dx%d フレーム=%d/%d 時間=%.3f 開始フレーム(シーン基準)=%d フィルタオブジェクト=%ls 個別=%d/%d "
			  L"シーン=%dx%d %d/%d fps スレッド=%lu",
			  o->width, o->height, o->frame, o->frame_total, o->time, o->frame_s, o->is_filter_object() ? L"はい" : L"いいえ",
			  o->index, o->num, s->width, s->height, s->rate, s->scale, static_cast<unsigned long>(GetCurrentThreadId()));
}

} // namespace af2::diag
