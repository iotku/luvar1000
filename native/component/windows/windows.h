// The little of Windows that components use apart from windows, for Linux. See README.md
//
// LUVAR_CODE_PAGE: what CP_ACP stands for. Files of old programs are in the encoding of one country, whatever the system here speaks.
#pragma once
#include <SDK/foobar2000.h>

// Those that others bring along there
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <iconv.h>
#include <strings.h>

#ifndef _USE_MATH_DEFINES
#undef M_PI // not defined there, so that components have variables of that name
#endif
#ifndef LUVAR_CODE_PAGE
#define LUVAR_CODE_PAGE 1252
#endif

using WCHAR = wchar_t;
using DWORD = uint32_t;
using LONG = int32_t;
using BOOL = int;
using HRESULT = int32_t;
using HANDLE = FILE*; // files are all that there is
constexpr HANDLE INVALID_HANDLE_VALUE = nullptr;
#define MAX_PATH 1024
#define _MAX_PATH MAX_PATH
#define _countof(a) (sizeof(a) / sizeof(*(a)))
#define SUCCEEDED(r) ((r) >= 0)
#define FAILED(r) ((r) < 0)
#define LOBYTE(w) (uint8_t((w) & 0xff))
#define HIBYTE(w) (uint8_t(((w) >> 8) & 0xff))
#define mmioFOURCC(a, b, c, d) (uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24)
#define FOURCC_RIFF mmioFOURCC('R', 'I', 'F', 'F')
#define FOURCC_LIST mmioFOURCC('L', 'I', 'S', 'T')
#define THIS_HINSTANCE nullptr
#define __declspec(x)
#define EXTERN_C extern "C"
struct IMAGE_DOS_HEADER {};

// ---- Encodings ----

enum { CP_ACP = 0, CP_UTF8 = 65001, MB_PRECOMPOSED = 1, MB_ERR_INVALID_CHARS = 8, WC_NO_BEST_FIT_CHARS = 1024 };
namespace windows_like {
inline std::string convert(const char* to, const char* from, const void* text, size_t bytes) { // leaves out what is no character
    std::string out;
    const iconv_t c = iconv_open(to, from);
    if (c == iconv_t(-1)) return out;
    char* in = const_cast<char*>(static_cast<const char*>(text));
    while (bytes) {
        char part[512];
        char* o = part;
        size_t left = sizeof part;
        const size_t r = iconv(c, &in, &bytes, &o, &left);
        const int why = errno;
        out.append(part, sizeof part - left);
        if (r == size_t(-1) && why != E2BIG && bytes) { ++in; --bytes; }
    }
    iconv_close(c);
    return out;
}
inline std::string page(unsigned number) {
    if (number == CP_UTF8) return "UTF-8";
    return "CP" + std::to_string(number == CP_ACP ? LUVAR_CODE_PAGE : number);
}
inline std::string utf8(const WCHAR* w) { return convert("UTF-8", "WCHAR_T", w, wcslen(w) * sizeof(WCHAR)); }
inline std::filesystem::path path(const WCHAR* w) {
    std::string s = utf8(w);
    for (char& c : s) if (c == '\\') c = '/';
    const std::filesystem::path p = s;
    std::error_code e;
    if (std::filesystem::exists(p, e)) return p;
    for (auto& i : std::filesystem::directory_iterator(p.parent_path().empty() ? "." : p.parent_path(), e)) // capital letters make no difference there
        if (!strcasecmp(i.path().filename().c_str(), p.filename().c_str())) return i.path();
    return p;
}
} // namespace windows_like

// length: -1 if the text ends in 0, which is then also in the result
inline int MultiByteToWideChar(unsigned page, DWORD, const char* from, int length, WCHAR* to, int size) {
    const std::string w = windows_like::convert("WCHAR_T", windows_like::page(page).c_str(), from, length < 0 ? strlen(from) : size_t(length));
    const int n = int(w.size() / sizeof(WCHAR)) + (length < 0);
    if (!size) return n;
    if (n > size) return 0;
    memcpy(to, w.data(), w.size());
    if (length < 0) to[n - 1] = 0;
    return n;
}
inline int WideCharToMultiByte(unsigned page, DWORD, const WCHAR* from, int length, char* to, int size, const char*, BOOL*) {
    const std::string s = windows_like::convert(windows_like::page(page).c_str(), "WCHAR_T", from, (length < 0 ? wcslen(from) : size_t(length)) * sizeof(WCHAR));
    const int n = int(s.size()) + (length < 0);
    if (!size) return n;
    if (n > size) return 0;
    memcpy(to, s.c_str(), size_t(n));
    return n;
}

// ---- Texts ----

inline int _wcsicmp(const WCHAR* a, const WCHAR* b) { return wcscasecmp(a, b); }
inline void wcsncpy_s(WCHAR* to, size_t size, const WCHAR* from, size_t count) { const size_t n = std::min({size - 1, count, wcslen(from)}); wmemcpy(to, from, n); to[n] = 0; }
inline void wcscpy_s(WCHAR* to, size_t size, const WCHAR* from) { wcsncpy_s(to, size, from, wcslen(from)); }
template <size_t N> void wcscpy_s(WCHAR (&to)[N], const WCHAR* from) { wcscpy_s(to, N, from); }
inline void strcpy_s(char* to, size_t size, const char* from) { snprintf(to, size, "%s", from); }
inline HRESULT StringCbPrintfW(WCHAR* to, size_t bytes, const WCHAR* format, ...) {
    std::wstring f = format; // %s is a wide text there
    for (size_t i = 0; (i = f.find(L"%s", i)) != f.npos; i += 3) f.replace(i, 2, L"%ls");
    va_list a;
    va_start(a, format);
    const int n = vswprintf(to, bytes / sizeof(WCHAR), f.c_str(), a);
    va_end(a);
    return n < 0 ? -1 : 0;
}

// ---- Paths ----

namespace windows_like {
inline const WCHAR* nameIn(const WCHAR* p) { const WCHAR* n = p; for (; *p; ++p) if (*p == '/' || *p == '\\') n = p + 1; return n; }
}
inline HRESULT PathCchFindExtension(const WCHAR* p, size_t, const WCHAR** out) { const WCHAR* dot = wcsrchr(windows_like::nameIn(p), '.'); *out = dot ? dot : p + wcslen(p); return 0; }
inline HRESULT PathCchAddBackslash(WCHAR* p, size_t size) {
    const size_t n = wcslen(p);
    if (n && (p[n - 1] == '/' || p[n - 1] == '\\')) return 0;
    if (n + 2 > size) return -1;
    p[n] = '/'; p[n + 1] = 0;
    return 0;
}
inline HRESULT PathCchRenameExtension(WCHAR* p, size_t size, const WCHAR* e) {
    const WCHAR* at;
    PathCchFindExtension(p, size, &at);
    if (size_t(at - p) + wcslen(e) + 1 > size) return -1;
    wcscpy(p + (at - p), e);
    return 0;
}
inline HRESULT PathCchCombine(WCHAR* out, size_t size, const WCHAR* a, const WCHAR* b) {
    std::wstring s = a;
    if (!s.empty() && s.back() != '/' && s.back() != '\\') s += '/';
    s += b;
    if (s.size() + 1 > size) return -1;
    wcscpy(out, s.c_str());
    return 0;
}
inline HRESULT PathCchRemoveFileSpec(WCHAR* p, size_t) { p[windows_like::nameIn(p) - p] = 0; return 0; }

// ---- Files, only to read ----

enum { GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, FILE_BEGIN = SEEK_SET, FILE_CURRENT = SEEK_CUR, FILE_END = SEEK_END };
constexpr DWORD INVALID_SET_FILE_POINTER = DWORD(-1);
inline HANDLE CreateFileW(const WCHAR* p, DWORD, DWORD, void*, DWORD, DWORD, int) { const auto f = windows_like::path(p); std::error_code e; return std::filesystem::is_regular_file(f, e) ? fopen(f.c_str(), "rbe") : nullptr; }
inline BOOL CloseHandle(HANDLE h) { return !fclose(h); }
inline BOOL ReadFile(HANDLE h, void* to, DWORD size, DWORD* got, void*) { *got = DWORD(fread(to, 1, size, h)); return !ferror(h); }
inline DWORD SetFilePointer(HANDLE h, int32_t offset, void*, DWORD from) { return fseek(h, offset, int(from)) ? INVALID_SET_FILE_POINTER : DWORD(ftell(h)); }
struct WIN32_FIND_DATA { DWORD nFileSizeHigh, nFileSizeLow; };
inline HANDLE FindFirstFileW(const WCHAR* p, WIN32_FIND_DATA* d) {
    const HANDLE h = CreateFileW(p, 0, 0, nullptr, 0, 0, 0);
    if (h) { fseek(h, 0, SEEK_END); d->nFileSizeHigh = 0; d->nFileSizeLow = DWORD(ftell(h)); }
    return h;
}
inline void FindClose(HANDLE h) { fclose(h); }
