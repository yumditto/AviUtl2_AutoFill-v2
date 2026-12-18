// 余白（はみ出す分の画像の拡張量）の計算
#pragma once

namespace af2 {

// 塗り1つ分の、余白に効く設定（すべてpx）
struct FillMargin {
	double grow = 0.0;		// 拡大縮小（マイナスは縮小なので余白に効かない）
	double blur = 0.0;		// ぼかしの半径
	double displace = 0.0;	// ディスプレイスの量
};

constexpr int kMaxMargin = 4096;

// fills の先頭 count 個を使う。フィルタオブジェクトでは常に0
int compute_margin(const FillMargin* fills, int count, double edge_blur, bool is_filter_object);

} // namespace af2
