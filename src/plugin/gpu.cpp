#include "gpu.h"

#include "log.h"
#include "shaders/pad_ps.h"

namespace af2::gpu {

namespace {
constexpr LPCWSTR kSrc = L"resource:af2_pad_src";
}

bool pad_object(FILTER_PROC_VIDEO* video, int width, int height, int margin_x, int margin_y) {
	if ((margin_x <= 0 && margin_y <= 0) || width <= 0 || height <= 0) return true;
	if (!video->copy_image_resource(kSrc, L"object")) {
		log::warn(L"余白：元画像のコピーに失敗");
		return false;
	}
	video->set_image_data(nullptr, width + margin_x * 2, height + margin_y * 2);

	struct Params {
		int offset_x, offset_y;
		int src_w, src_h;
	} params = { margin_x, margin_y, width, height };
	static_assert(sizeof(Params) % 16 == 0, "constant buffer size");

	LPCWSTR resources[] = { kSrc };
	bool ok = video->exec_pixelshader_data(g_pad_ps, static_cast<int>(sizeof(g_pad_ps)), L"object", resources, 1, &params,
										   static_cast<int>(sizeof(params)), nullptr, nullptr);
	if (!ok) log::warn(L"余白：シェーダーの実行に失敗");
	video->release_image_resource(kSrc);
	return ok;
}

} // namespace af2::gpu
