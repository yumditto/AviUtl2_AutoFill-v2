// 入力の画像が前のフレームと同じかを見分けるための要約（S15）。src/shaders/digest_ps.hlsl と同じ計算
// 16×16 px ごとに 44bit の値にする（11bit × 4。16bit浮動小数で正確に表せる 0〜2047）
#pragma once
#include <cstdint>
#include <vector>

namespace af2 {

constexpr int kDigestBlock = 16;
constexpr int digest_size(int px) { return (px + kDigestBlock - 1) / kDigestBlock; }

// image：乗算済みの RGBA（16bit浮動小数）。color：色も入れる（入れなければアルファだけ）
// out：digest_size(width) × digest_size(height) × 4 の16bit浮動小数
void digest_image(const uint16_t* image, int width, int height, bool color, std::vector<uint16_t>& out);

} // namespace af2
