// Windows 以外で設定項目の定義を検査するための最小の代わり（テスト専用）
#pragma once
#include <cstdint>
typedef const wchar_t* LPCWSTR;
typedef const char* LPCSTR;
typedef unsigned char BYTE;
typedef uint32_t DWORD;
typedef void* HINSTANCE;
typedef void* HWND;
#ifndef EXTERN_C
#define EXTERN_C extern "C"
#endif
