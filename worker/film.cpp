// Visualisations whose pictures go into a video. They are to draw each picture of it once, however long that takes and
// however fast the computer is. So the component gets a clock of ours, which goes on by one picture at a time, everything
// that waits for a time waits for that clock, and whoever has drawn a picture is held until the next one is wanted.
// Until the first is wanted, that clock goes as any other, so that the component can start, and the user can set it up.
#include "host.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace {

struct Drawn { uint32_t width = 0, height = 0; std::vector<uint32_t> pixels; int which = -1; bool late = false; }; // the last two as with filmDrawn()
using Ticks = int64_t; // of 100 ns, as Windows counts
using Real = std::chrono::steady_clock;
constexpr Ticks kSecond = 10000000, kMilli = 10000;

std::atomic<bool> g_on{false}, g_runs{false};
std::atomic<Ticks> g_now{0}, g_limit{0}; // the clock, and where it stops until the next picture

// Reading the clock takes time, too, as some do nothing else until it is late enough
Ticks now() { return g_now < g_limit ? g_now.fetch_add(1) : g_now.load(); }

struct Due {
    Ticks at = 0, each = 0;     // each: 0 if once
    std::function<bool()> fire; // must not wait. false: it is of no use any more
    uint32_t step = 0;          // when it last did
};
// Not those of C++: with the runtime of Wine 10, wait_for() of std::condition_variable keeps the mutex
struct Mutex {
    SRWLOCK it = SRWLOCK_INIT;
    void lock() { AcquireSRWLockExclusive(&it); }
    void unlock() { ReleaseSRWLockExclusive(&it); }
};
struct Changed {
    CONDITION_VARIABLE it = CONDITION_VARIABLE_INIT;
    void tell() { WakeAllConditionVariable(&it); }
    void waitFor(std::unique_lock<Mutex>& lock, DWORD ms) { SleepConditionVariableSRW(&it, &lock.mutex()->it, ms, 0); }
    template <class F> void wait(std::unique_lock<Mutex>& lock, F done) { while (!done()) waitFor(lock, INFINITE); }
};
Mutex g_mutex; // for what follows
Changed g_changed;
std::map<std::pair<uintptr_t, uintptr_t>, Due> g_dues; // by what they belong to
std::map<DWORD, std::vector<HANDLE>> g_waiting; // threads that do nothing, and what for
std::map<PTP_TIMER, int> g_calls; // timers of the thread pool, and how often they are still to be handled
struct Wanted { uint32_t number; lv::bridge::SoundData sound; };
std::deque<Wanted> g_wanted;    // pictures
uint32_t g_step = 0;            // the one that is drawn, from 1 on
uint32_t g_rate = 0;            // a second
int g_since = 0;                // how often something was drawn since it has its size, before the first one
bool g_any = false;             // something was drawn in a way that we notice
std::optional<Drawn> g_picture;
std::deque<std::pair<uint32_t, std::optional<Drawn>>> g_done; // on their way to the player, by number
DWORD g_drawer = 0;    // the thread that drew last
bool g_byTimer = false; // and whether it did so for a timer of the thread pool
int g_held = 0;        // threads that have drawn
uint32_t g_asked = 0, g_looked = 0; // look() by number: what the windows' thread had to do before that is done
HWND g_window = nullptr;
SIZE g_size = {};

void addDue(uintptr_t a, uintptr_t b, Ticks at, Ticks each, std::function<bool()> fire) {
    { std::lock_guard<Mutex> lock(g_mutex); auto& d = g_dues[{a, b}]; d.at = at; d.each = each; d.fire = std::move(fire); }
    g_changed.tell();
}
bool removeDue(uintptr_t a, uintptr_t b) { std::lock_guard<Mutex> lock(g_mutex); return g_dues.erase({a, b}) != 0; }

// The next one up to that time, if there is one. Those that repeat do so once for each picture. Locked
bool fireNext(Ticks until) {
    auto next = g_dues.end();
    for (auto i = g_dues.begin(); i != g_dues.end(); ++i) if (i->second.at <= until && (!g_step || i->second.step != g_step) && (next == g_dues.end() || i->second.at < next->second.at)) next = i;
    if (next == g_dues.end()) return false;
    Due& d = next->second;
    if (d.at > g_now) g_now = d.at;
    d.step = g_step;
    const bool useful = d.fire();
    if (!useful || !d.each) g_dues.erase(next);
    else d.at = std::max(d.at + d.each, g_now.load());
    return true;
}

// Waiting

void wake(HANDLE by) { // locked
    for (auto i = g_waiting.begin(); i != g_waiting.end();) i = std::find(i->second.begin(), i->second.end(), by) != i->second.end() ? g_waiting.erase(i) : std::next(i);
}
struct Idle { // this thread, from here on, until it ends
    // more: something else than these can end it, too
    Idle(const HANDLE* all, DWORD count, bool more = false) {
        const DWORD me = GetCurrentThreadId();
        std::lock_guard<Mutex> lock(g_mutex);
        auto& w = g_waiting[me];
        w.assign(all, all + count);
        if (more) w.push_back(nullptr);
        if (me == g_drawer) g_changed.tell();
    }
    ~Idle() { std::lock_guard<Mutex> lock(g_mutex); g_waiting.erase(GetCurrentThreadId()); }
};
struct Alarm { // for the thread that waits
    const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~Alarm() { CloseHandle(event); }
};
class Wait { // for that long at most
    static HANDLE alarm() { static thread_local Alarm a; return a.event; }
public:
    const HANDLE late = alarm();
    explicit Wait(DWORD ms) {
        ResetEvent(late);
        addDue(uintptr_t(late), 0, now() + ms * kMilli, 0, [e = late] { wake(e); SetEvent(e); return true; });
    }
    ~Wait() { removeDue(uintptr_t(late), 0); }
};
bool timed(DWORD ms) { return ms && ms != INFINITE; }

DWORD WINAPI sleepEx(DWORD ms, BOOL alertable) {
    if (!timed(ms)) return SleepEx(ms, alertable);
    const Wait w(ms);
    const Idle idle(&w.late, 1, alertable != FALSE);
    return WaitForSingleObjectEx(w.late, INFINITE, alertable) == WAIT_IO_COMPLETION ? WAIT_IO_COMPLETION : 0;
}
void WINAPI sleep(DWORD ms) { sleepEx(ms, FALSE); }
DWORD WINAPI waitForManyEx(DWORD count, const HANDLE* all, BOOL every, DWORD ms, BOOL alertable) {
    if (!ms || count > MAXIMUM_WAIT_OBJECTS) return WaitForMultipleObjectsEx(count, all, every, ms, alertable);
    if (!timed(ms) || every || count == MAXIMUM_WAIT_OBJECTS) {
        const Idle idle(all, count, alertable != FALSE);
        return WaitForMultipleObjectsEx(count, all, every, ms, alertable);
    }
    const Wait w(ms);
    std::vector<HANDLE> more(all, all + count);
    more.push_back(w.late);
    const Idle idle(more.data(), count + 1, alertable != FALSE);
    const DWORD r = WaitForMultipleObjectsEx(count + 1, more.data(), FALSE, INFINITE, alertable);
    return r == WAIT_OBJECT_0 + count ? WAIT_TIMEOUT : r;
}
DWORD WINAPI waitForMany(DWORD count, const HANDLE* all, BOOL every, DWORD ms) { return waitForManyEx(count, all, every, ms, FALSE); }
DWORD WINAPI waitForOneEx(HANDLE h, DWORD ms, BOOL alertable) { return ms ? waitForManyEx(1, &h, FALSE, ms, alertable) : WaitForSingleObjectEx(h, ms, alertable); }
DWORD WINAPI waitForOne(HANDLE h, DWORD ms) { return waitForOneEx(h, ms, FALSE); }
DWORD WINAPI waitForMessagesEx(DWORD count, const HANDLE* all, DWORD ms, DWORD which, DWORD how) {
    if (!ms || count >= MAXIMUM_WAIT_OBJECTS) return MsgWaitForMultipleObjectsEx(count, all, ms, which, how);
    if (!timed(ms) || (how & MWMO_WAITALL) || count == MAXIMUM_WAIT_OBJECTS - 1) {
        const Idle idle(all, count, true);
        return MsgWaitForMultipleObjectsEx(count, all, ms, which, how);
    }
    const Wait w(ms);
    std::vector<HANDLE> more(all, all + count);
    more.push_back(w.late);
    const Idle idle(more.data(), count + 1, true);
    const DWORD r = MsgWaitForMultipleObjectsEx(count + 1, more.data(), INFINITE, which, how);
    return r == WAIT_OBJECT_0 + count ? WAIT_TIMEOUT : r == WAIT_OBJECT_0 + count + 1 ? WAIT_OBJECT_0 + count : r;
}
DWORD WINAPI waitForMessages(DWORD count, const HANDLE* all, BOOL every, DWORD ms, DWORD which) { return waitForMessagesEx(count, all, ms, which, every ? MWMO_WAITALL : 0); }
BOOL WINAPI nextMessageW(MSG* m, HWND w, UINT first, UINT last) { const Idle idle(nullptr, 0, true); return GetMessageW(m, w, first, last); }
BOOL WINAPI nextMessageA(MSG* m, HWND w, UINT first, UINT last) { const Idle idle(nullptr, 0, true); return GetMessageA(m, w, first, last); }
HRESULT WINAPI waitForScreen() { return S_OK; }

// Clocks. Each begins where that of Windows was

Ticks fileTime() { FILETIME f; GetSystemTimeAsFileTime(&f); return Ticks(uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime); }
LONGLONG frequency() { static const LONGLONG f = [] { LARGE_INTEGER v; QueryPerformanceFrequency(&v); return v.QuadPart; }(); return f; }
struct Began {
    LONGLONG counter = [] { LARGE_INTEGER v; QueryPerformanceCounter(&v); return v.QuadPart; }();
    ULONGLONG ticks = GetTickCount64();
    Ticks date = fileTime();
};
const Began& began() { static const Began b; return b; }

LONGLONG counter() { const Ticks t = now(); return began().counter + t / kSecond * frequency() + t % kSecond * frequency() / kSecond; }
BOOL WINAPI queryCounter(LARGE_INTEGER* out) { out->QuadPart = counter(); return TRUE; }
long long __cdecl runtimeCounter() { return counter(); }
ULONGLONG WINAPI ticks64() { return began().ticks + ULONGLONG(now() / kMilli); }
DWORD WINAPI ticks32() { return DWORD(ticks64()); }
long __cdecl runtimeClock() { return long(now() / kMilli); }
void WINAPI date(FILETIME* out) { const Ticks t = began().date + now(); *out = {DWORD(t), DWORD(uint64_t(t) >> 32)}; }
constexpr Ticks k1970 = 116444736000000000;
long long __cdecl runtimeDate() { return began().date + now() - k1970; }
struct RuntimeTime { long long seconds; long nanoseconds; };
void __cdecl runtimeSleep(const RuntimeTime* until) {
    const Ticks left = until->seconds * kSecond + until->nanoseconds / 100 + k1970 - began().date - now();
    if (left > 0) sleep(DWORD(std::min<Ticks>((left + kMilli - 1) / kMilli, 0xFFFFFFFE)));
}

// Timers

Ticks dueOf(const LARGE_INTEGER& t) { return t.QuadPart < 0 ? now() - t.QuadPart : std::max<Ticks>(t.QuadPart - began().date, 0); }

// A window gets the message from us. While it has not taken the last one, there is no other, as with those of Windows
std::set<std::pair<HWND, UINT_PTR>> g_posted; // locked
LRESULT CALLBACK seeMessage(int code, WPARAM removed, LPARAM l) {
    const MSG& m = *reinterpret_cast<const MSG*>(l);
    if (code >= 0 && removed == PM_REMOVE && m.message == WM_TIMER) { std::lock_guard<Mutex> lock(g_mutex); g_posted.erase({m.hwnd, m.wParam}); }
    return CallNextHookEx(nullptr, code, removed, l);
}
UINT_PTR WINAPI setTimer(HWND w, UINT_PTR id, UINT ms, TIMERPROC f) {
    static std::atomic<UINT_PTR> next{0x7000};
    const DWORD thread = w ? GetWindowThreadProcessId(w, nullptr) : GetCurrentThreadId();
    if (!thread) return 0;
    if (!w && !id) id = ++next;
    {
        static std::set<DWORD> seen;
        std::lock_guard<Mutex> lock(g_mutex);
        if (seen.insert(thread).second) SetWindowsHookExW(WH_GETMESSAGE, &seeMessage, nullptr, thread);
        g_posted.erase({w, id});
    }
    const Ticks each = std::max<Ticks>(ms, USER_TIMER_MINIMUM) * kMilli;
    addDue(uintptr_t(w), id, now() + each, each, [=] {
        if (!g_posted.insert({w, id}).second) return true;
        g_waiting.erase(thread); // it has something to do
        return (w ? PostMessageW(w, WM_TIMER, id, LPARAM(f)) : PostThreadMessageW(thread, WM_TIMER, id, LPARAM(f))) != 0;
    });
    return id ? id : 1;
}
BOOL WINAPI killTimer(HWND w, UINT_PTR id) { return removeDue(uintptr_t(w), id) || KillTimer(w, id); }

BOOL WINAPI setWaitableTimerEx(HANDLE h, const LARGE_INTEGER* due, LONG each, PTIMERAPCROUTINE f, void* with, REASON_CONTEXT* why, ULONG late) {
    if (f || !due) return SetWaitableTimerEx(h, due, each, f, with, why, late); // it is called in this thread, which only Windows can do
    LARGE_INTEGER later;
    later.QuadPart = -365 * 24 * 3600 * kSecond;
    if (!SetWaitableTimer(h, &later, 0, nullptr, nullptr, FALSE)) return FALSE; // no longer signalled
    addDue(uintptr_t(h), 1, dueOf(*due), each * kMilli, [h] {
        LARGE_INTEGER at;
        at.QuadPart = 0;
        wake(h);
        return SetWaitableTimer(h, &at, 0, nullptr, nullptr, FALSE) != 0;
    });
    return TRUE;
}
BOOL WINAPI setWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG each, PTIMERAPCROUTINE f, void* with, BOOL) { return setWaitableTimerEx(h, due, each, f, with, nullptr, 0); }
BOOL WINAPI cancelWaitableTimer(HANDLE h) { removeDue(uintptr_t(h), 1); return CancelWaitableTimer(h); }

thread_local bool t_timer = false; // it handles one
struct PoolCall { PTP_TIMER_CALLBACK function; void* with; };
void CALLBACK poolCall(PTP_CALLBACK_INSTANCE instance, void* p, PTP_TIMER t) {
    const PoolCall& c = *static_cast<PoolCall*>(p);
    { std::lock_guard<Mutex> lock(g_mutex); g_waiting.erase(GetCurrentThreadId()); }
    t_timer = true;
    c.function(instance, c.with, t);
    t_timer = false;
    {
        std::lock_guard<Mutex> lock(g_mutex);
        g_waiting[GetCurrentThreadId()]; // it is the pool's again
        if (const auto i = g_calls.find(t); i != g_calls.end() && i->second) --i->second;
    }
    g_changed.tell();
}
PTP_TIMER WINAPI newPoolTimer(PTP_TIMER_CALLBACK f, void* with, PTP_CALLBACK_ENVIRON where) { return CreateThreadpoolTimer(&poolCall, new PoolCall{f, with}, where); } // kept, as a call may still come
void stopPoolTimer(PTP_TIMER t) { removeDue(uintptr_t(t), 2); std::lock_guard<Mutex> lock(g_mutex); g_calls.erase(t); }
void WINAPI setPoolTimer(PTP_TIMER t, FILETIME* due, DWORD each, DWORD late) {
    if (!due) { stopPoolTimer(t); return SetThreadpoolTimer(t, nullptr, 0, late); }
    LARGE_INTEGER at;
    at.LowPart = due->dwLowDateTime;
    at.HighPart = LONG(due->dwHighDateTime);
    addDue(uintptr_t(t), 2, dueOf(at), each * kMilli, [t] { FILETIME soon = {}; ++g_calls[t]; SetThreadpoolTimer(t, &soon, 0, 0); return true; });
}
void WINAPI awaitPoolTimer(PTP_TIMER t, BOOL cancel) { if (cancel) stopPoolTimer(t); WaitForThreadpoolTimerCallbacks(t, cancel); }
void WINAPI closePoolTimer(PTP_TIMER t) { stopPoolTimer(t); CloseThreadpoolTimer(t); }

// With LUVAR_TRACE_FILM=1, where the time goes: a line for each 120 pictures
struct Spent { std::atomic<int> times{0}; std::atomic<int64_t> all{0}; }; // microseconds
Spent g_spent[size_t(FilmPart::Count)];
bool traced() { static const bool on = GetEnvironmentVariableA("LUVAR_TRACE_FILM", nullptr, 0) != 0; return on; }
void tellSpent() {
    static const char* const names[] = {"new pictures", "to see that there is none", "waited for on the card", "read from there", "presented", "sent"};
    char line[400] = "film:";
    for (size_t i = 0; i < size_t(FilmPart::Count); ++i) {
        const int n = g_spent[i].times.exchange(0);
        const double ms = double(g_spent[i].all.exchange(0)) / 1000;
        if (n) sprintf_s(line + strlen(line), sizeof line - strlen(line), " %d %s (%.2f ms each)", n, names[i], ms / n);
    }
    fprintf(stderr, "%s\n", line);
    fflush(stderr);
}

// Pictures

struct Order { // what has to be known to say that there is no new picture
    int asked = 0;
    bool active = false; // something may be about to draw
};
double since(Real::time_point t) { return std::chrono::duration<double>(Real::now() - t).count(); }

// Whether whoever drew last waits for the clock to go on: for that alone, or for something else, too, which another thread may do.
// Locked
enum class Waits { No, Also, Only };
Waits waitsForClock() {
    const auto w = g_waiting.find(g_drawer);
    if (w == g_waiting.end()) return Waits::No;
    if (w->second.empty()) return g_byTimer ? Waits::Only : Waits::No; // it was given back to the pool
    const auto ours = std::count_if(w->second.begin(), w->second.end(), [](HANDLE h) { return h && (g_dues.count({uintptr_t(h), 0}) || g_dues.count({uintptr_t(h), 1})); });
    return !ours ? Waits::No : size_t(ours) < w->second.size() ? Waits::Also : Waits::Only;
}

void look() { PostMessageW(g_window, WM_FILM, ++g_asked, 0); } // locked

void send(uint32_t number, std::optional<Drawn> p) {
    const FilmClock clock(FilmPart::Send);
    if (p && p->which >= 0) sendFilmDrawn(number, p->width, p->height, [&](uint32_t* to) { readDrawing(p->which, to); });
    else if (p && !p->pixels.empty()) sendFilmDrawn(number, p->width, p->height, [&](uint32_t* to) { memcpy(to, p->pixels.data(), p->pixels.size() * 4); });
    else sendFilmDrawn(number, 0, 0, {});
    if (p) sparePixels(std::move(p->pixels));
}

void film() {
    std::unique_lock<Mutex> lock(g_mutex);
    // It starts, as if it was in a window
    const auto start = Real::now();
    std::optional<Real::time_point> ready; // all but its first picture
    auto asked = start;
    for (;;) {
        g_changed.waitFor(lock, 1);
        const Ticks t = Ticks(since(start) * kSecond);
        g_limit = t;
        while (fireNext(t)) {}
        if (t > g_now) g_now = t;
        if (g_wanted.empty() || !g_window || !g_rate) continue;
        if (!ready) ready = Real::now();
        if (g_any && (g_since > 2 || since(*ready) > 3)) break; // what was under way may still have the size before
        if (g_any) continue;
        if (since(asked) > 0.5) { asked = Real::now(); look(); }
        // Not every way of drawing is noticed, but one colour is hardly a picture
        const auto& p = g_picture;
        const bool plain = !p || std::all_of(p->pixels.begin(), p->pixels.end(), [&](uint32_t v) { return v == p->pixels[0]; });
        if (since(*ready) > (plain ? 6 : 2)) break;
    }
    const Ticks first = g_now;
    const uint32_t rate = g_rate;
    g_runs = true;
    double slowest = 1;
    int alone = 0; // how often nothing was drawn after that, since something was
    const auto canSend = [] { return !g_done.empty() && !(g_done.front().second && g_done.front().second->late); };
    const auto sendDone = [&] { // locked, but not meanwhile. In their order, so those after one that is late wait
        while (canSend()) {
            auto next = std::move(g_done.front());
            g_done.pop_front();
            lock.unlock();
            send(next.first, std::move(next.second));
            lock.lock();
        }
    };
    for (;;) {
        if (g_wanted.empty()) sendDone(); // the player waits for them
        while (g_wanted.empty() && !g_done.empty()) {
            lock.unlock();
            const bool there = fetchDrawing();
            lock.lock();
            if (!there && !canSend()) { auto& p = *g_done.front().second; p.late = false; p.which = -1; } // it is lost
            sendDone();
        }
        g_changed.wait(lock, [] { return !g_wanted.empty(); });
        const uint32_t next = g_wanted.front().number;
        useSound(std::move(g_wanted.front().sound)); // only now, as several may be wanted already
        g_wanted.pop_front();
        const auto began = Real::now();
        const Ticks at = first + Ticks(g_step) * kSecond / rate;
        g_limit = at + kSecond / rate - 1;
        if (at > g_now) g_now = at;
        ++g_step;
        Order o;
        o.active = g_held > 0;
        if (!g_any) g_picture.reset();
        g_changed.tell();
        while (fireNext(at)) o.active = true;
        sendDone(); // while the next one is drawn
        const DWORD windows = GetWindowThreadProcessId(g_window, nullptr);
        const double patience = std::clamp(slowest * 8, 0.25, 5.0);
        bool quiet = false; // it waited, and nothing was due
        auto busy = began; // when whoever draws last did something
        for (bool first = true; g_any ? !g_picture : true; first = false) {
            if (!first || waitsForClock() == Waits::No) g_changed.waitFor(lock, 1);
            if (g_any && g_picture) break;
            const bool idle = g_waiting.count(g_drawer) && std::none_of(g_calls.begin(), g_calls.end(), [](auto& c) { return c.second > 0; });
            if (!idle) busy = Real::now();
            if ((idle || g_drawer == windows || !g_any || !o.active) && fireNext(g_limit)) { o.active = true; quiet = false; busy = Real::now(); continue; }
            const double gone = since(began);
            if (gone > 0.05 && canSend()) { sendDone(); if (gone < patience) continue; } // whoever draws may wait for room
            if (gone > patience) break;
            if (g_any && idle) {
                quiet = true;
                const Waits w = waitsForClock();
                if (w == Waits::Only || (w == Waits::Also && alone >= 20 && g_step % 32)) break; // it was never something else so far
            }
            if (!g_any || g_drawer == windows) {
                if (o.asked && g_looked != g_asked) continue; // it still draws, or does something else
                if (o.asked == (o.active ? 2 : 1) && gone > (o.active && g_any ? 0.004 : 0)) break;
                if (o.asked < 2) { ++o.asked; look(); }
            } else if (idle ? since(busy) > 0.003 : !o.active && gone > 0.005) break; // it will not be before the clock goes on
        }
        if (g_any) alone = !g_picture ? alone + quiet : quiet ? 0 : alone;
        filmSpent(g_picture ? FilmPart::Draw : FilmPart::None, since(began));
        if (traced() && g_step % 120 == 0) tellSpent();
        if (g_any && g_picture) slowest = std::max(since(began), slowest * 0.95);
        g_done.emplace_back(next, std::exchange(g_picture, {}));
    }
}

} // namespace

void filmSpent(FilmPart part, double seconds) {
    if (!traced()) return;
    auto& s = g_spent[size_t(part)];
    ++s.times;
    s.all += int64_t(seconds * 1e6);
}
bool filming() { return g_on; }
bool filmRuns() { return g_runs; }
void beginFilm() {
    if (g_on) throw exception_io_data("a film was begun already");
    began();
    g_on = true;
    std::thread(film).detach(); // until the worker ends
}
void filmWindow(HWND window, SIZE size) {
    std::lock_guard<Mutex> lock(g_mutex);
    g_window = window;
    if (g_size.cx != size.cx || g_size.cy != size.cy) g_since = 0;
    g_size = size;
}
void filmFrom(uint32_t rate) {
    if (!g_on || g_runs || !rate) throw exception_io_data("this is no panel for a film, or one that runs already");
    std::lock_guard<Mutex> lock(g_mutex);
    g_rate = rate;
}
void filmStep(uint32_t number, lv::bridge::SoundData&& sound) {
    { std::lock_guard<Mutex> lock(g_mutex); g_wanted.push_back({number, std::move(sound)}); }
    g_changed.tell();
}
void filmLooked(uint32_t which, std::vector<uint32_t>&& pixels) {
    {
        std::lock_guard<Mutex> lock(g_mutex);
        g_looked = which;
        if (!g_any) g_picture = Drawn{uint32_t(g_size.cx), uint32_t(g_size.cy), std::move(pixels)};
    }
    g_changed.tell();
}
bool filmNeedsLook() { std::lock_guard<Mutex> lock(g_mutex); return !g_any; }

void filmFetched(int which, bool good) {
    std::lock_guard<Mutex> lock(g_mutex);
    const auto see = [&](std::optional<Drawn>& p) { if (p && p->late && p->which == which) { p->late = false; if (!good) p->which = -1; } };
    see(g_picture);
    for (auto& d : g_done) see(d.second);
}
void filmDrawn(HWND w, int which, bool late) {
    if (!g_on || !isWatched(w)) { if (which >= 0) readDrawing(which, nullptr); return; }
    HWND window;
    SIZE size;
    {
        std::lock_guard<Mutex> lock(g_mutex);
        window = g_window;
        size = g_size;
        if (!g_any) g_picture.reset();
        g_any = true;
        g_drawer = GetCurrentThreadId();
        g_byTimer = t_timer;
        if (!g_step) { ++g_since; g_changed.tell(); return; } // which: only once a film runs, so there is a step then
    }
    std::vector<uint32_t> pixels;
    if (which < 0) pixels = wholeDrawing(window, size);
    std::unique_lock<Mutex> lock(g_mutex);
    const int before = g_picture ? g_picture->which : -1; // of another thread, that is not needed now
    g_picture = Drawn{uint32_t(size.cx), uint32_t(size.cy), std::move(pixels), which, late};
    const uint32_t mine = g_step;
    ++g_held;
    if (before >= 0) { lock.unlock(); readDrawing(before, nullptr); lock.lock(); }
    g_changed.tell();
    g_changed.wait(lock, [&] { return g_step != mine; });
    --g_held;
}

void* filmFunction(const char* name) {
    if (!g_on) return nullptr;
    static const struct { const char* name; void* function; } all[] = {
        {"QueryPerformanceCounter", reinterpret_cast<void*>(&queryCounter)}, {"_Query_perf_counter", reinterpret_cast<void*>(&runtimeCounter)},
        {"GetTickCount", reinterpret_cast<void*>(&ticks32)}, {"GetTickCount64", reinterpret_cast<void*>(&ticks64)}, {"timeGetTime", reinterpret_cast<void*>(&ticks32)},
        {"clock", reinterpret_cast<void*>(&runtimeClock)}, {"GetSystemTimeAsFileTime", reinterpret_cast<void*>(&date)}, {"GetSystemTimePreciseAsFileTime", reinterpret_cast<void*>(&date)},
        {"_Xtime_get_ticks", reinterpret_cast<void*>(&runtimeDate)}, {"_Thrd_sleep", reinterpret_cast<void*>(&runtimeSleep)},
        {"Sleep", reinterpret_cast<void*>(&sleep)}, {"SleepEx", reinterpret_cast<void*>(&sleepEx)},
        {"WaitForSingleObject", reinterpret_cast<void*>(&waitForOne)}, {"WaitForSingleObjectEx", reinterpret_cast<void*>(&waitForOneEx)},
        {"WaitForMultipleObjects", reinterpret_cast<void*>(&waitForMany)}, {"WaitForMultipleObjectsEx", reinterpret_cast<void*>(&waitForManyEx)},
        {"MsgWaitForMultipleObjects", reinterpret_cast<void*>(&waitForMessages)}, {"MsgWaitForMultipleObjectsEx", reinterpret_cast<void*>(&waitForMessagesEx)},
        {"GetMessageW", reinterpret_cast<void*>(&nextMessageW)}, {"GetMessageA", reinterpret_cast<void*>(&nextMessageA)},
        {"DwmFlush", reinterpret_cast<void*>(&waitForScreen)}, {"SetTimer", reinterpret_cast<void*>(&setTimer)}, {"KillTimer", reinterpret_cast<void*>(&killTimer)},
        {"SetWaitableTimer", reinterpret_cast<void*>(&setWaitableTimer)}, {"SetWaitableTimerEx", reinterpret_cast<void*>(&setWaitableTimerEx)}, {"CancelWaitableTimer", reinterpret_cast<void*>(&cancelWaitableTimer)},
        {"CreateThreadpoolTimer", reinterpret_cast<void*>(&newPoolTimer)}, {"SetThreadpoolTimer", reinterpret_cast<void*>(&setPoolTimer)}, {"WaitForThreadpoolTimerCallbacks", reinterpret_cast<void*>(&awaitPoolTimer)}, {"CloseThreadpoolTimer", reinterpret_cast<void*>(&closePoolTimer)},
    };
    for (auto& f : all) if (!strcmp(f.name, name)) return f.function;
    return nullptr;
}
