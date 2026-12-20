// 進行度の時間表（進行度モード）。
// 進行度のトラックをオブジェクトの各フレームで読んだ値を持ち、
// 「何秒の時点で、どこまで塗られていたか（t）」と、その逆「t まで塗られたのは何秒か」を返す。
// 塗り2〜5の開始・終了・繰り返しは「その秒数だけ前の進行度」で帯を作るので、進行度のイージングがそのまま遅れて付く
#pragma once
#include <vector>

namespace af2 {

class ProgressTimeline {
public:
	static constexpr double kFull = 1e30;  // 100% 以上：届く所を全部埋める

	// progress[i] はオブジェクトの i フレーム目の進行度（%）
	void build(std::vector<double> progress, double fps);
	bool empty() const { return progress_.empty(); }
	// 進行度が時間で変わるか（キーフレームやイージングがあるか）
	bool animated() const { return animated_; }
	const std::vector<double>& values() const { return progress_; }

	// sec 秒（オブジェクトの先頭から）の進行度。0秒より前は 0、最後より後は最後の値。フレームの間は直線でつなぐ
	double progress_at(double sec) const;
	// sec 秒の t（t_max は 100% の t）。100% 以上は kFull
	double t_at(double sec, double t_max) const;
	// 進行度が progress になる秒のうち、near_sec にいちばん近い物（フレームの間は直線で）。見つからなければ false
	bool sec_matching(double progress, double near_sec, double& out) const;
	// t まで初めて届いた秒。届いていなければ最後の秒
	double sec_reaching(double t, double t_max) const;

private:
	std::vector<double> progress_, running_max_;
	double fps_ = 30.0;
	bool animated_ = false;
};

} // namespace af2
