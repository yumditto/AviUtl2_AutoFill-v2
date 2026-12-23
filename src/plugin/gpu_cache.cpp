#include "gpu_cache.h"

#include <d3d11.h>

#include <atomic>
#include <cstring>

#include "log.h"

namespace af2::gpu {

namespace {

constexpr size_t kMinPixels = 128 * 1024;				 // これより小さい画像は、送る方が手間が少ない
constexpr size_t kMaxTotalBytes = size_t{ 384 } << 20;	 // 全エフェクトの合計の上限（VRAM）

std::atomic<size_t> g_bytes{ 0 };
// 0 = まだ確かめていない、1 = 使える、−1 = 使わない
std::atomic<int> g_state{ 0 };

void give_up(const wchar_t* why) {
	if (g_state.exchange(-1) != -1) log::warn(L"[AutoFill2] T を GPU に置いておけない（%ls）。毎フレーム送る", why);
}

template <typename T>
void release(T*& p) {
	if (p) p->Release();
	p = nullptr;
}

bool same_shape(const D3D11_TEXTURE2D_DESC& d, int w, int h) {
	return d.Width == static_cast<UINT>(w) && d.Height == static_cast<UINT>(h) && d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT &&
		   d.MipLevels == 1 && d.ArraySize == 1 && d.SampleDesc.Count == 1 && d.Usage == D3D11_USAGE_DEFAULT;
}

} // namespace

void CachedTexture::reset() {
	g_bytes -= bytes_;
	bytes_ = 0;
	uses_ = 0;
	release(texture_);
	release(device_);
}

bool send_cached(FILTER_PROC_VIDEO* v, LPCWSTR name, const std::vector<uint16_t>& data, int w, int h, CachedTexture& c) {
	const size_t bytes = data.size() * sizeof(uint16_t);
	auto send = [&] { return v->set_image_resource_data(name, data.data(), w, h, w * 8, INPUT_PIXEL_FORMAT::HF64); };
	// 1回しか使わない物（動画など、毎フレーム変わる物）は置かない
	if (c.uses_ < 2) c.uses_++;
	if (g_state.load() < 0 || c.uses_ < 2 || static_cast<size_t>(w) * static_cast<size_t>(h) < kMinPixels) return send();
	if (!c.texture_ && g_bytes.load() + bytes > kMaxTotalBytes) return send();

	v->create_image_resource(name, nullptr, w, h);
	ID3D11Texture2D* target = v->get_image_resource_texture2d(name);
	if (!target) return send();
	D3D11_TEXTURE2D_DESC desc{};
	target->GetDesc(&desc);
	if (!same_shape(desc, w, h)) {
		give_up(L"画像リソースの形式が違う");
		return send();
	}
	ID3D11Device* device = nullptr;
	target->GetDevice(&device);
	if (!device) return send();
	if (c.device_ != device) {
		release(c.texture_);
		release(c.device_);
		g_bytes -= c.bytes_;
		c.bytes_ = 0;
	}
	if (!c.texture_) {
		// 1スレッド専用のデバイスは、別のスレッドで片付けられないので使わない
		if (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) {
			give_up(L"1スレッド専用のデバイス");
			release(device);
			return send();
		}
		D3D11_TEXTURE2D_DESC own = desc;
		own.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		own.CPUAccessFlags = 0;
		own.MiscFlags = 0;
		D3D11_SUBRESOURCE_DATA init{};
		init.pSysMem = data.data();
		init.SysMemPitch = static_cast<UINT>(w) * 8;
		if (FAILED(device->CreateTexture2D(&own, &init, &c.texture_)) || !c.texture_) {
			c.texture_ = nullptr;
			release(device);
			return send();	// VRAM が足りないなど
		}
		c.device_ = device;
		device->AddRef();
		c.bytes_ = bytes;
		g_bytes += bytes;
	}
	ID3D11DeviceContext* context = nullptr;
	device->GetImmediateContext(&context);
	release(device);
	if (!context) return send();
	context->CopyResource(target, c.texture_);
	release(context);

	// 最初の1回だけ、今までどおり送った物と両方読み戻して、中身が同じか確かめる
	if (g_state.load() == 0) {
		const LPCWSTR kCheck = L"resource:af2_gpu_check";
		std::vector<uint16_t> copied(data.size()), sent(data.size());
		const bool same = v->set_image_resource_data(kCheck, data.data(), w, h, w * 8, INPUT_PIXEL_FORMAT::HF64) &&
						  v->get_image_resource_data(kCheck, sent.data(), w, h, w * 8, OUTPUT_PIXEL_FORMAT::HF64) &&
						  v->get_image_resource_data(name, copied.data(), w, h, w * 8, OUTPUT_PIXEL_FORMAT::HF64) &&
						  std::memcmp(copied.data(), sent.data(), bytes) == 0;
		v->release_image_resource(kCheck);
		if (!same) {
			give_up(L"コピーした中身が違う");
			c.reset();
			return send();
		}
		if (g_state.exchange(1) == 0) log::info(L"[AutoFill2] T を GPU に置いて使い回す（%dx%d で中身が同じと確認）", w, h);
	}
	return true;
}

} // namespace af2::gpu
