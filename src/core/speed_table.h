// t と秒の対応（docs/01_構成案.md 4章）
// 速度モード：t(秒) = ∫ 速度 dt × 露出。フレームごとの速度を台形で足した表
#pragma once
#include <vector>

namespace af2 {

class SpeedTable {
public:
	// speeds：フレーム0〜N-1の速度（px/秒）。fps：1秒のフレーム数
	void build(const std::vector<double>& speeds, double fps, double exposure);
	// 一定の速度（表を作れないときの代わり）
	void build_constant(double speed, double fps, double exposure, int frames);

	bool empty() const { return t_.empty(); }
	double fps() const { return fps_; }
	// フレーム位置（小数可）での t。表の外は端の速度で延ばす
	double t_at_frame(double frame) const;
	double t_at_sec(double sec) const { return t_at_frame(sec * fps_); }
	// t に届く秒（速度が0の区間は最初に届いた時刻）。届かなければ最後の速度で延ばす
	double sec_at_t(double t) const;

	const std::vector<double>& values() const { return t_; }

private:
	std::vector<double> t_;
	double fps_ = 30.0;
	double first_rate_ = 0.0;  // 表の前を延ばすときの t/フレーム
	double last_rate_ = 0.0;   // 表の後を延ばすときの t/フレーム
};

} // namespace af2
