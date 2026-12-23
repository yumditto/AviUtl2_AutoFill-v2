#include "readback.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>

#include "core/half.h"
#include "core/image.h"
#include "log.h"

namespace af2::readback {

namespace {

constexpr size_t kMinPixels = 64 * 1024;  // 測るのに使う画像の大きさ（小さいと差が出ない）
constexpr int kRounds = 12;				  // それぞれの方法で測る回数

enum Method { kRgba = 0, kHalf = 1, kUndecided = 2 };

// 速い方を決めるための記録（全エフェクトで1つ）
struct Trial {
	std::mutex mutex;
	Method use = kUndecided;
	bool checked = false;
	int count[2] = {};
	double best[2] = { 1e30, 1e30 };  // 1M ピクセルあたりの ms（いちばん速かった回）
};
Trial g_trial;

// 16bit浮動小数のアルファ → 0〜255 の表
const uint8_t* half_to_alpha() {
	static const std::vector<uint8_t> table = [] {
		std::vector<uint8_t> t(65536);
		for (size_t i = 0; i < t.size(); i++) {
			const float v = half_to_float(static_cast<uint16_t>(i));
			t[i] = v > 0.0f ? static_cast<uint8_t>(std::lround(std::min(v, 1.0f) * 255.0f)) : uint8_t{ 0 };	 // NaN は0
		}
		return t;
	}();
	return table.data();
}

void read_rgba(FILTER_PROC_VIDEO* v, size_t n, std::vector<PIXEL_RGBA>& pixels, std::vector<uint8_t>& alpha) {
	pixels.resize(n);
	alpha.resize(n);
	v->get_image_data(pixels.data());
	const PIXEL_RGBA* src = pixels.data();
	uint8_t* dst = alpha.data();
	for (size_t i = 0; i < n; i++) dst[i] = src[i].a;
}

bool read_half(FILTER_PROC_VIDEO* v, int w, int h, std::vector<uint8_t>& alpha) {
	static thread_local std::vector<uint16_t> buffer;
	const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
	buffer.resize(n * 4);
	if (!v->get_image_resource_data(L"object", buffer.data(), w, h, w * 8, OUTPUT_PIXEL_FORMAT::HF64)) return false;
	alpha.resize(n);
	const uint8_t* table = half_to_alpha();
	const uint16_t* src = buffer.data();
	uint8_t* dst = alpha.data();
	for (size_t i = 0; i < n; i++) dst[i] = table[src[i * 4 + 3]];
	return true;
}

} // namespace

bool read_input(FILTER_PROC_VIDEO* v, int w, int h, bool need_color, std::vector<PIXEL_RGBA>& pixels, std::vector<uint8_t>& alpha) {
	const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
	if (need_color) {
		read_rgba(v, n, pixels, alpha);
		return true;
	}
	Method use = kUndecided;
	bool measure = false;
	{
		std::lock_guard<std::mutex> lock(g_trial.mutex);
		use = g_trial.use;
		if (use == kUndecided) {
			use = kRgba;
			if (n >= kMinPixels) {
				if (!g_trial.checked) {
					// 最初の1回は両方で読み、中身が同じか確かめる
					g_trial.checked = true;
					std::vector<uint8_t> other;
					read_rgba(v, n, pixels, alpha);
					if (!read_half(v, w, h, other) || other != alpha) {
						g_trial.use = kRgba;
						log::info(L"[AutoFill2] 読み戻し：HF64 では同じ値にならないので、今までの方法を使う");
					}
					return true;
				}
				measure = true;
				use = g_trial.count[kHalf] < g_trial.count[kRgba] ? kHalf : kRgba;
			}
		}
	}
	const auto start = std::chrono::steady_clock::now();
	if (use == kHalf) {
		if (!read_half(v, w, h, alpha)) {
			{
				std::lock_guard<std::mutex> lock(g_trial.mutex);
				g_trial.use = kRgba;
			}
			read_rgba(v, n, pixels, alpha);
			return true;
		}
	} else {
		read_rgba(v, n, pixels, alpha);
	}
	if (measure) {
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() * 1e6 / static_cast<double>(n);
		std::lock_guard<std::mutex> lock(g_trial.mutex);
		if (g_trial.use == kUndecided) {
			g_trial.count[use]++;
			g_trial.best[use] = std::min(g_trial.best[use], ms);
			if (g_trial.count[kRgba] >= kRounds && g_trial.count[kHalf] >= kRounds) {
				g_trial.use = g_trial.best[kHalf] < g_trial.best[kRgba] ? kHalf : kRgba;
				log::info(L"[AutoFill2] 読み戻しの速さ（100万ピクセルあたり）：RGBA %.2f ms、HF64 %.2f ms → %ls を使う", g_trial.best[kRgba],
						  g_trial.best[kHalf], g_trial.use == kHalf ? L"HF64" : L"RGBA");
			}
		}
	}
	return true;
}

} // namespace af2::readback
