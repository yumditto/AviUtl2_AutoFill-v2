#include "readback.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>

#include "core/digest.h"
#include "core/half.h"
#include "core/image.h"
#include "log.h"
#include "shaders/digest_ps.h"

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
						log::verbose(L"読み戻し：HF64 では同じ値にならないので、今までの方法を使う");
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
				log::verbose(L"読み戻しの速さ（100万ピクセルあたり）：RGBA %.2f ms、HF64 %.2f ms → %ls を使う", g_trial.best[kRgba],
						  g_trial.best[kHalf], g_trial.use == kHalf ? L"HF64" : L"RGBA");
			}
		}
	}
	return true;
}

namespace {

constexpr int kDigestChecks = 3;	   // 要約が正しいかを、CPU の計算と比べる回数（色なし・色ありで別々）
constexpr int kChangingFrames = 4;	   // これだけ続けて変わったら、しばらく要約を作らない
constexpr int kRestFrames = 30;
std::atomic<bool> g_digest_off{ false };
std::atomic<int> g_digest_checks[2]{ 0, 0 };

bool read_digest(FILTER_PROC_VIDEO* v, int w, int h, bool need_color, std::vector<uint16_t>& out) {
	const LPCWSTR kDigest = L"resource:af2_digest";
	const int dw = digest_size(w), dh = digest_size(h);
	v->create_image_resource(kDigest, nullptr, dw, dh);
	int params[4] = { kDigestBlock, need_color ? 1 : 0, 0, 0 };
	LPCWSTR res[] = { L"object" };
	out.resize(static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4);
	const bool ok = v->exec_pixelshader_data(g_digest_ps, static_cast<int>(sizeof(g_digest_ps)), kDigest, res, 1, params, static_cast<int>(sizeof(params)), nullptr, nullptr) &&
					v->get_image_resource_data(kDigest, out.data(), dw, dh, dw * 8, OUTPUT_PIXEL_FORMAT::HF64);
	v->release_image_resource(kDigest);
	return ok;
}

} // namespace

bool input_unchanged(FILTER_PROC_VIDEO* v, int w, int h, bool need_color, InputState& state, bool& fresh) {
	fresh = false;
	const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
	if (n < kMinPixels || g_digest_off || state.rest > 0) {
		state.rest = std::max(state.rest - 1, 0);
		state.valid = false;
		return false;
	}
	static thread_local std::vector<uint16_t> now, image, expected;
	bool ok = read_digest(v, w, h, need_color, now);
	if (ok && g_digest_checks[need_color] < kDigestChecks) {
		// 最初の数回は、同じ計算を CPU でもして確かめる（読めない・計算が違う環境では使わない）
		g_digest_checks[need_color]++;
		image.resize(n * 4);
		ok = v->get_image_resource_data(L"object", image.data(), w, h, w * 8, OUTPUT_PIXEL_FORMAT::HF64);
		if (ok) digest_image(image.data(), w, h, need_color, expected);
		ok = ok && now == expected;
		log::verbose(L"入力の画像の要約：%ls（%dx%d）", ok ? L"CPU の計算と同じ" : L"CPU の計算と違うので使わない", w, h);
	}
	if (!ok) {
		g_digest_off = true;
		state.valid = false;
		return false;
	}
	if (state.valid && state.width == w && state.height == h && state.color == need_color && state.digest == now) {
		state.changed = 0;
		return true;
	}
	if (++state.changed >= kChangingFrames) state.rest = kRestFrames;
	state.digest = now;
	state.width = w;
	state.height = h;
	state.color = need_color;
	state.valid = false;
	fresh = true;
	return false;
}

} // namespace af2::readback
