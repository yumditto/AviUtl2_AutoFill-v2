//----------------------------------------------------------------------------------
//	AutoFill2（仮名） フィルタプラグイン for AviUtl ExEdit2
//	絵柄に沿って、始点から塗りが伸びていくアニメーションを作る
//----------------------------------------------------------------------------------
#include "sdk.h"

#include "af2_version.h"
#include "diag.h"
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
	L"AutoFill2",										 // プラグインの名前（仮。公開名はS9で決める）
	nullptr,											 // ラベルの初期値（既定）
	L"AutoFill2（仮） version " AF2_VERSION_STRING,		 // プラグインの情報
	nullptr,											 // 設定項目（GetFilterPluginTable で入れる）
	func_proc_video,
	nullptr,
	func_create,
	func_destroy,
};

} // namespace

EXTERN_C __declspec(dllexport) void InitializeLogger(LOG_HANDLE* logger) { af2::log::set_handle(logger); }

EXTERN_C __declspec(dllexport) bool InitializePlugin(DWORD version) {
	// RequiredVersion の番号の形式は未確認（docs/05 #8）なので、本体の番号を覚えてログに出すだけにする。
	// 実機では、ここで出したログはログ画面に出なかった。最初の描画のときにもう一度出す（diag.cpp）
	af2::g_host_version = version;
	af2::log::info(L"[AutoFill2] 読み込み：本体のバージョン番号=%lu、設定項目=%d個", static_cast<unsigned long>(version),
				   af2::ui::item_count());
	return true;
}

EXTERN_C __declspec(dllexport) void UninitializePlugin() {}

EXTERN_C __declspec(dllexport) FILTER_PLUGIN_TABLE* GetFilterPluginTable(void) {
	g_table.items = af2::ui::item_list();
	return &g_table;
}
