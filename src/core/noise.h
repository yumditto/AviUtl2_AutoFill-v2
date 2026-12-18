// シードで再現できるフラクタルノイズ（ノイズ始点、S3の乱流ノイズでも使う）
// 3次元のグラディエントノイズを複雑さの数だけ重ねる。z に「変化」を入れると模様がなめらかに変わる
#pragma once
#include <cstdint>

namespace af2 {

class FractalNoise {
public:
	explicit FractalNoise(uint32_t seed);
	// 戻り値はおおよそ −1〜1（重ねた数で割ってある）
	double fbm(double x, double y, double z, int octaves) const;
	// 0〜1 に直し、コントラスト（%、100で標準）を掛ける
	double value01(double x, double y, double z, int octaves, double contrast_percent) const;

private:
	double gradient_noise(double x, double y, double z) const;
	uint8_t perm_[512];
};

} // namespace af2
