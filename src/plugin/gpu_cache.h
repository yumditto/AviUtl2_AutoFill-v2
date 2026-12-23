// T と形を GPU に置いたままにする（同じ物を毎フレーム CPU から送らないため）
// "resource:xxxx" はフィルタ処理のあとに破棄されるので、自前のテクスチャに持っておき、使うときに GPU の中でコピーする
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "sdk.h"

struct ID3D11Texture2D;
struct ID3D11Device;

namespace af2::gpu {

// 自前のテクスチャ1枚（R16G16B16A16_FLOAT）。中身を作り直したら reset する
class CachedTexture {
public:
	CachedTexture() = default;
	CachedTexture(const CachedTexture&) = delete;
	CachedTexture& operator=(const CachedTexture&) = delete;
	~CachedTexture() { reset(); }
	void reset();

private:
	friend bool send_cached(FILTER_PROC_VIDEO*, LPCWSTR, const std::vector<uint16_t>&, int, int, CachedTexture&);
	ID3D11Texture2D* texture_ = nullptr;
	ID3D11Device* device_ = nullptr;  // 作ったときのデバイス（変わったら作り直す）
	size_t bytes_ = 0;
	int uses_ = 0;	// 同じ中身を送った回数
};

// data（HF64、w × h × 4）を画像リソース name に入れる。
// 同じ中身を2回以上使うときは、テクスチャに置いた物をコピーする。使えないときは今までどおり CPU から送る（結果は同じ）
bool send_cached(FILTER_PROC_VIDEO* video, LPCWSTR name, const std::vector<uint16_t>& data, int w, int h, CachedTexture& cache);

} // namespace af2::gpu
