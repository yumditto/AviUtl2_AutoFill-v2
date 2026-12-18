#include "diag.h"

#include <d3d11.h>

#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include "core/half.h"
#include "items.h"
#include "log.h"
#include "shaders/diag_probe_ps.h"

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

// Tの渡し方（docs/01 6章）：HF64 で送った16bit浮動小数が、シェーダーでそのまま見えるか。
// アルファ1の値が全部一致すれば、T を2つの16bitに分けて渡せる。アルファ0.5も1つ送って、乗算済みへの変換の有無を見る
void test_hf64(FILTER_PROC_VIDEO* v) {
	constexpr int N = 256;
	std::vector<uint16_t> in(N * 4);
	uint32_t x = 2463534242u;
	for (int i = 0; i < N; i++) {
		for (int c = 0; c < 3; c++) {
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			uint16_t h = static_cast<uint16_t>(x & 0x7bffu);	// 有限の値（正）
			if (i < 8) h = static_cast<uint16_t>(i * 3 + c);	// 非正規化数
			in[i * 4 + c] = h;
		}
		in[i * 4 + 3] = float_to_half(1.0f);
	}
	in[N - 1] = float_to_half(0.5f);  // 最後の1つは半透明（r=g=b=0.5、a=0.5）
	in[(N - 1) * 4 + 0] = in[(N - 1) * 4 + 1] = in[(N - 1) * 4 + 2] = in[(N - 1) * 4 + 3] = float_to_half(0.5f);

	const LPCWSTR kIn = L"resource:af2_diag_hf_in";
	const LPCWSTR kOut = L"resource:af2_diag_hf_out";
	if (!v->set_image_resource_data(kIn, in.data(), N, 1, N * 8, INPUT_PIXEL_FORMAT::HF64)) {
		log::info(L"[AutoFill2][診断] HF64：set_image_resource_data が失敗");
		return;
	}
	log_texture(L"HF64で作ったリソース", v->get_image_resource_texture2d(kIn));
	v->create_image_resource(kOut, nullptr, N, 2);
	LPCWSTR res[] = { kIn };
	std::vector<uint16_t> out(N * 2 * 4);
	if (!v->exec_pixelshader_data(g_diag_probe_ps, static_cast<int>(sizeof(g_diag_probe_ps)), kOut, res, 1, nullptr, 0, nullptr,
								  nullptr) ||
		!v->get_image_resource_data(kOut, out.data(), N, 2, N * 8, OUTPUT_PIXEL_FORMAT::HF64)) {
		log::info(L"[AutoFill2][診断] HF64：シェーダーの実行か読み戻しに失敗");
		v->release_image_resource(kIn);
		v->release_image_resource(kOut);
		return;
	}
	int exact = 0, denorm_ok = 0;
	int first_bad = -1;
	for (int i = 0; i < N - 1; i++) {
		bool ok = true;
		for (int c = 0; c < 3; c++) ok = ok && out[i * 4 + c] == in[i * 4 + c];
		ok = ok && out[(N + i) * 4] == in[i * 4 + 3];  // 2行目の r = 送ったアルファ
		if (ok) {
			exact++;
			if (i < 8) denorm_ok++;
		} else if (first_bad < 0) {
			first_bad = i;
		}
	}
	log::info(L"[AutoFill2][診断] HF64（アルファ1）：完全一致 %d / %d（うち非正規化数 %d / 8）", exact, N - 1, denorm_ok);
	if (first_bad >= 0) {
		const int i = first_bad;
		log::info(L"[AutoFill2][診断]   最初の不一致 #%d：送った(%04x,%04x,%04x,%04x) 見えた(%04x,%04x,%04x,%04x)", i, in[i * 4], in[i * 4 + 1],
				  in[i * 4 + 2], in[i * 4 + 3], out[i * 4], out[i * 4 + 1], out[i * 4 + 2], out[(N + i) * 4]);
	}
	const int k = N - 1;
	log::info(L"[AutoFill2][診断] HF64で(0.5,0.5,0.5,0.5)を送る → シェーダーでは(%.3f,%.3f,%.3f,%.3f)（0.25なら乗算済みへ変換されている）",
			  half_to_float(out[k * 4]), half_to_float(out[k * 4 + 1]), half_to_float(out[k * 4 + 2]), half_to_float(out[(N + k) * 4]));
	v->release_image_resource(kIn);
	v->release_image_resource(kOut);
}

void run(FILTER_PROC_VIDEO* v) {
	log::info(L"[AutoFill2][診断] 開始（S1の診断ビルド。Tの渡し方 docs/01 6章 を確かめる）");
	log_texture(L"オブジェクトの画像", v->get_image_texture2d());
	test_hf64(v);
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
