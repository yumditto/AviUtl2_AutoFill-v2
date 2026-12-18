// エフェクトごとのデータ（FLAG_USERDATA）
// func_create はオブジェクトと関係なく呼ばれることがあるので、ここでは小さい物だけを持つ
// GPUの物は描画時に作る。Tのキャッシュは S1 でここに足す
#pragma once
#include <cstdint>
#include <mutex>

namespace af2 {

struct EffectData {
	int64_t effect_id = 0;
	std::mutex mutex;
	bool object_logged = false;
	int last_margin = -1;  // 余白が変わったときだけログに出す（S0の確認用）
	double last_margin_inputs = -1.0;
};

} // namespace af2
