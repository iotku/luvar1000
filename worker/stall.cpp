// Says when a visualisation stands still though the player waits for its next picture: which preset of MilkDrop it had opened last,
// and where its threads are. Nothing can be done about it from here, but without this nobody could tell what is at fault.
#include "host.h"

#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace {

constexpr ULONGLONG kLong = 5000, kLonger = 20000; // milliseconds without a picture
constexpr unsigned kRegular = 30;                  // pictures, after which one that stops is remarkable
constexpr int kMost = 20;                          // times that are told

std::atomic<ULONGLONG> g_drawn{0}, g_alive{0}, g_heard{0}, g_since{0}; // a picture; the main thread; the last sound, while it plays; when the player began to wait, or 0
std::atomic<unsigned> g_pictures{0};
std::mutex g_presetMutex;
std::wstring g_preset;

bool isTheirs(const void* address) { // of a component, or of what draws for it
    HMODULE m = nullptr;
    wchar_t path[MAX_PATH] = {}, windows[MAX_PATH] = {};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const wchar_t*>(address), &m)) return false;
    if (m == GetModuleHandleW(nullptr) || !GetModuleFileNameW(m, path, MAX_PATH - 1)) return false;
    const wchar_t* const name = wcsrchr(path, L'\\');
    if (name && !_wcsicmp(name + 1, L"wined3d.dll")) return true;
    const UINT n = GetWindowsDirectoryW(windows, MAX_PATH);
    return n && n < MAX_PATH && _wcsnicmp(path, windows, n);
}
bool tellThread(DWORD id, bool main) {
    const HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
    if (!t) return false;
    CONTEXT at = {};
    at.ContextFlags = CONTEXT_FULL;
    bool known = false;
    // Nothing else while it is stopped, as it may hold any lock
    if (SuspendThread(t) != DWORD(-1)) { known = GetThreadContext(t, &at); ResumeThread(t); }
    CloseHandle(t);
    if (!known) return false;
    const std::vector<const void*> calls = callsFrom(at, 24);
    bool theirs = main;
    for (const void* c : calls) theirs = theirs || isTheirs(c);
    if (!theirs) return false;
    std::string all;
    for (const void* c : calls) all += (all.empty() ? "" : " < ") + placeOf(c);
    fprintf(stderr, "worker: its %sthread %lx is at %s\n", main ? "main " : "", id, all.c_str());
    return true;
}
void tellThreads() {
    const DWORD main = mainThread();
    tellThread(main, true);
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (all == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 e = {sizeof e};
    int told = 0;
    for (BOOL more = Thread32First(all, &e); more && told < 8; more = Thread32Next(all, &e))
        if (e.th32OwnerProcessID == GetCurrentProcessId() && e.th32ThreadID != main && e.th32ThreadID != GetCurrentThreadId()) told += tellThread(e.th32ThreadID, false);
    CloseHandle(all);
}

void watch() {
    ULONGLONG began = 0, lastDrawn = 0, lastAlive = 0; // of the one that was told
    bool twice = false, wasStill = false, wasStuck = false;
    for (int told = 0;; Sleep(500)) {
        const ULONGLONG drawn = g_drawn, alive = g_alive, since = g_since, heard = g_heard, now = GetTickCount64();
        if (began && (!wasStill || drawn > lastDrawn) && (!wasStuck || alive > lastAlive)) {
            fprintf(stderr, "worker: the visualisation goes on, after %.0f seconds\n", double(now - began) / 1000);
            fflush(stderr);
            began = 0;
            g_pictures = 0;
        }
        if (filmRuns() || !since || now - heard > 1000) continue; // nobody looks, or nothing plays
        const auto gone = [&](ULONGLONG last) { last = std::max(last, since); return now > last ? now - last : 0; };
        const bool stuck = gone(alive) > kLong, still = g_pictures >= kRegular && gone(drawn) > kLong;
        if (began ? twice || now - began < kLonger : told >= kMost || (!stuck && !still)) continue;
        if (!began) {
            ++told;
            twice = false;
            wasStill = still; lastDrawn = drawn;
            wasStuck = stuck; lastAlive = alive;
            began = now - std::max(stuck ? gone(alive) : 0, still ? gone(drawn) : 0);
            fprintf(stderr, "worker: a visualisation stands still%s\n", atPreset().c_str());
        } else {
            twice = true;
            fprintf(stderr, "worker: it still does, after %.0f seconds\n", double(now - began) / 1000);
        }
        tellThreads();
        fflush(stderr);
    }
}

} // namespace

std::string atPreset() {
    std::lock_guard<std::mutex> lock(g_presetMutex);
    return g_preset.empty() ? "" : " at the preset " + std::string(pfc::stringcvt::string_utf8_from_wide(g_preset.c_str()).get_ptr());
}
void stallDrawn() { g_drawn = GetTickCount64(); ++g_pictures; }
void stallAlive() {
    g_alive = GetTickCount64();
    static const bool once = (std::thread(watch).detach(), true);
    (void)once;
}
void stallWanted(bool on) {
    if (!on) g_since = 0;
    else if (!g_since) g_since = GetTickCount64();
}
void stallHeard(bool playing) { if (playing) g_heard = GetTickCount64(); }

// MilkDrop opens its presets with this. It looks into all of them in the background, too, but then as text
errno_t __cdecl openFile(FILE** out, const wchar_t* path, const wchar_t* how) {
    const size_t n = path ? wcslen(path) : 0;
    if (n > 5 && !_wcsicmp(path + n - 5, L".milk") && how && !wcscmp(how, L"rb")) {
        std::lock_guard<std::mutex> lock(g_presetMutex);
        g_preset = path;
    }
    static const auto theirs = reinterpret_cast<errno_t(__cdecl*)(FILE**, const wchar_t*, const wchar_t*)>(GetProcAddress(GetModuleHandleW(L"ucrtbase.dll"), "_wfopen_s"));
    return theirs(out, path, how);
}
