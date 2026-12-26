#include "log.h"

#include <cstdarg>
#include <cwchar>
#include <iterator>

#include "af2_version.h"

namespace af2::log {

namespace {

LOG_HANDLE* g_handle = nullptr;

enum class Level { Info, Verbose, Warn, Error };

void write(Level level, const wchar_t* format, va_list args) {
	if (!g_handle) return;
	constexpr size_t kSize = 1024;
	constexpr wchar_t kPrefix[] = L"[" AF2_PRODUCT_TITLE L"] ";
	constexpr size_t kPrefixLength = std::size(kPrefix) - 1;
	wchar_t buffer[kSize];
	std::wmemcpy(buffer, kPrefix, kPrefixLength + 1);
	if (std::vswprintf(buffer + kPrefixLength, kSize - kPrefixLength, format, args) < 0) buffer[kSize - 1] = L'\0';
	switch (level) {
	case Level::Info:
		if (g_handle->info) g_handle->info(g_handle, buffer);
		break;
	case Level::Verbose:
		if (g_handle->verbose) g_handle->verbose(g_handle, buffer);
		break;
	case Level::Warn:
		if (g_handle->warn) g_handle->warn(g_handle, buffer);
		break;
	case Level::Error:
		if (g_handle->error) g_handle->error(g_handle, buffer);
		break;
	}
}

} // namespace

void set_handle(LOG_HANDLE* handle) { g_handle = handle; }

void info(const wchar_t* format, ...) {
	va_list args;
	va_start(args, format);
	write(Level::Info, format, args);
	va_end(args);
}

void verbose(const wchar_t* format, ...) {
	va_list args;
	va_start(args, format);
	write(Level::Verbose, format, args);
	va_end(args);
}

void warn(const wchar_t* format, ...) {
	va_list args;
	va_start(args, format);
	write(Level::Warn, format, args);
	va_end(args);
}

void error(const wchar_t* format, ...) {
	va_list args;
	va_start(args, format);
	write(Level::Error, format, args);
	va_end(args);
}

} // namespace af2::log
