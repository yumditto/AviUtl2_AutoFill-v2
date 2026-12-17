#include "log.h"

#include <cstdarg>
#include <cwchar>

namespace af2::log {

namespace {

LOG_HANDLE* g_handle = nullptr;

enum class Level { Info, Warn, Error };

void write(Level level, const wchar_t* format, va_list args) {
	if (!g_handle) return;
	wchar_t buffer[1024];
	int n = std::vswprintf(buffer, 1024, format, args);
	if (n < 0) buffer[1023] = L'\0';
	switch (level) {
	case Level::Info:
		if (g_handle->info) g_handle->info(g_handle, buffer);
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
