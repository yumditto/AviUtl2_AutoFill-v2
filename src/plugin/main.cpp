//----------------------------------------------------------------------------------
//	InkSprout：絵柄に沿って塗りが伸びるフィルタプラグイン for AviUtl ExEdit2
//	絵柄に沿って、始点から塗りが伸びていくアニメーションを作る
//----------------------------------------------------------------------------------
#include "sdk.h"

#include "af2_version.h"
#include "effect_data.h"
#include "items.h"
#include "log.h"
#include "proc_video.h"

namespace af2 {
DWORD g_host_version = 0;
}

namespace {

bool func_proc_video(FILTER_PROC_VIDEO* video) { return af2::proc_video(video); }

void* func_create(int64_t effect_id) {
	auto* data = new af2::EffectData();
	data->effect_id = effect_id;
	return data;
}

void func_destroy(int64_t /*effect_id*/, void* userdata) { delete static_cast<af2::EffectData*>(userdata); }

FILTER_PLUGIN_TABLE g_table = {
	FILTER_PLUGIN_TABLE::FLAG_VIDEO | FILTER_PLUGIN_TABLE::FLAG_FILTER | FILTER_PLUGIN_TABLE::FLAG_USERDATA,
	AF2_PRODUCT_TITLE,									 // プラグインの名前（CMakeLists.txt で決める）
	nullptr,											 // ラベルの初期値（既定）
	AF2_PRODUCT_TITLE L" version " AF2_VERSION_STRING L" By yumditto",  // プラグインの情報
	nullptr,											 // 設定項目（GetFilterPluginTable で入れる）
	func_proc_video,
	nullptr,
	func_create,
	func_destroy,
};

} // namespace

EXTERN_C __declspec(dllexport) void InitializeLogger(LOG_HANDLE* logger) { af2::log::set_handle(logger); }

EXTERN_C __declspec(dllexport) bool InitializePlugin(DWORD version) {
	// ここで出したログはログ画面に出なかった（実機）ので、番号を覚えて、最初の描画のときに出す（proc_video.cpp）
	af2::g_host_version = version;
	return true;
}

// 必要な本体のバージョン番号。v2.1.22 で 2012200（実機で InitializePlugin が受け取った値。docs/05 #8）
EXTERN_C __declspec(dllexport) DWORD RequiredVersion() { return 2012200; }

EXTERN_C __declspec(dllexport) void UninitializePlugin() {}

EXTERN_C __declspec(dllexport) FILTER_PLUGIN_TABLE* GetFilterPluginTable(void) {
	g_table.items = af2::ui::item_list();
	return &g_table;
}
