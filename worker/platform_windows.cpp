// What platform.h promises, with Windows. What has to do with windows is in main.cpp.
#include "host.h"

#include <cstdio>

extern "C" foobar2000_client* __cdecl foobar2000_get_interface(foobar2000_api*, HINSTANCE);

using lv::bridge::Bytes;

void beginThread() { CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
uint64_t ticks() { return GetTickCount64(); }
double exactSeconds() {
    static const double each = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1.0 / double(f.QuadPart); }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) * each;
}
bool inEnvironment(const char* name) { return GetEnvironmentVariableA(name, nullptr, 0) != 0; }
void everySecond(void (*what)()) {
    static void (*each)() = nullptr;
    each = what;
    SetTimer(nullptr, 0, 1000, [](HWND, UINT, UINT_PTR, DWORD) { each(); });
}

bool postAndWait(std::function<void()> what, int milliseconds) {
    const HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr); // stays, as it may be used later than here
    postToMain([what = std::move(what), done] { what(); SetEvent(done); });
    return WaitForSingleObject(done, DWORD(milliseconds)) == WAIT_OBJECT_0;
}
void endProcess(int code) {
    TerminateProcess(GetCurrentProcess(), UINT(code));
    for (;;) Sleep(INFINITE);
}

// ---- Pipes ----

static HANDLE g_in, g_out;
bool takePipes() {
    g_in = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE self = GetCurrentProcess();
    return DuplicateHandle(self, GetStdHandle(STD_OUTPUT_HANDLE), self, &g_out, 0, FALSE, DUPLICATE_SAME_ACCESS);
}
bool readPipe(void* p, size_t n) {
    auto b = static_cast<uint8_t*>(p);
    while (n) {
        DWORD got = 0;
        if (!ReadFile(g_in, b, DWORD(n), &got, nullptr) || !got) return false;
        b += got; n -= got;
    }
    return true;
}
bool writePipe(const void* p, size_t size) {
    for (size_t done = 0; done < size;) {
        DWORD n = 0;
        if (!WriteFile(g_out, static_cast<const uint8_t*>(p) + done, DWORD(size - done), &n, nullptr)) return false;
        done += n;
    }
    return true;
}

// ---- Settings ----

const char* const kSettingsFile = "settings";
static std::wstring configFile(const std::string& name) { // a path in the folder, or empty. Also before anything else is ready
    static const std::wstring folder = [] {
        wchar_t path[4096] = {};
        const DWORD n = GetEnvironmentVariableW(L"LUVAR_COMPONENT_SETTINGS", path, 4096);
        std::wstring out = n && n < 4096 ? L"Z:" + std::wstring(path) + L"/" : L"";
        for (wchar_t& c : out) if (c == L'/') c = L'\\';
        return out;
    }();
    return folder.empty() ? L"" : folder + pfc::stringcvt::string_wide_from_utf8(name.c_str()).get_ptr();
}
bool keepsSettings() { return !configFile("").empty(); }
Bytes readSettings(const std::string& name) {
    Bytes out;
    const std::wstring path = configFile(name);
    if (path.empty()) return out;
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    uint8_t part[65536];
    for (DWORD n = 0; ReadFile(h, part, sizeof part, &n, nullptr) && n;) out.insert(out.end(), part, part + n);
    CloseHandle(h);
    return out;
}
bool writeSettings(const std::string& name, const Bytes& data) {
    const std::wstring path = configFile(name), temporary = path + L".new";
    const HANDLE h = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    bool ok = h != INVALID_HANDLE_VALUE && (data.empty() || WriteFile(h, data.data(), DWORD(data.size()), &n, nullptr)) && n == data.size();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (ok && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    fprintf(stderr, "cannot save component settings (Windows error %lu)\n", GetLastError());
    return false;
}
void tidyMemory() {} // Windows does that itself
SettingsLock::SettingsLock() : held_(CreateMutexW(nullptr, FALSE, L"LuvarComponentSettings")) { WaitForSingleObject(held_, 5000); }
SettingsLock::~SettingsLock() { ReleaseMutex(held_); CloseHandle(held_); }
std::string profileFolder() {
    std::wstring dir = configFile("profile");
    if (dir.empty()) {
        wchar_t temporary[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, temporary);
        dir = std::wstring(temporary) + L"component-profile";
    }
    CreateDirectoryW(dir.substr(0, dir.rfind(L'\\')).c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);
    return std::string("file://") + pfc::stringcvt::string_utf8_from_wide(dir.c_str()).get_ptr();
}

// ---- Components ----

foobar2000_client* openModule(const std::string& path, foobar2000_api* api) {
    pfc::stringcvt::string_wide_from_utf8 wide(path.c_str());
    addComponentFolder(path.c_str());
    HMODULE dll = LoadLibraryExW(wide, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!dll) {
        DWORD e = GetLastError();
        throw RequestError(e == ERROR_BAD_EXE_FORMAT ? "component is for a different architecture"
                                                     : "cannot load component (Windows error " + std::to_string(e) + ")");
    }
    fillRuntime(dll);
    awaitDrawing();
    using GetInterface = foobar2000_client*(__cdecl*)(foobar2000_api*, HINSTANCE);
    auto getInterface = (GetInterface)GetProcAddress(dll, "foobar2000_get_interface");
    if (!getInterface) { FreeLibrary(dll); throw RequestError("not an audio component"); }
    return getInterface(api, dll);
}
foobar2000_client* ownServices(foobar2000_api* api) { return foobar2000_get_interface(api, GetModuleHandleW(nullptr)); }
bool runGuarded(bool (*what)(void*), void* with, bool otherwise) {
    __try { return what(with); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return otherwise; }
}

TimeLimit::TimeLimit(int seconds) : over_(CreateWaitableTimerW(nullptr, TRUE, nullptr)) { // stays signalled
    LARGE_INTEGER t;
    t.QuadPart = -10'000'000LL * seconds;
    SetWaitableTimer(over_, &t, 0, nullptr, nullptr, FALSE);
}
TimeLimit::~TimeLimit() { CloseHandle(over_); }
bool TimeLimit::is_aborting() const { return WaitForSingleObject(over_, 0) == WAIT_OBJECT_0; }
