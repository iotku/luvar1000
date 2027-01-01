// luvar-host: loads components compiled for Linux and serves them over the bridge protocol (docs/bridge-protocol.md), as
// the worker does under Wine. Most of it is in worker/, see worker/platform.h. Here is how this process begins and ends,
// its main loop, and what else platform.h promises.
#include "host.h"

#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <malloc.h>
#include <link.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <future>
#include <list>
#include <thread>

using lv::bridge::Bytes;

extern "C" foobar2000_client* foobar2000_get_interface(foobar2000_api*, void*);

// ---- Threads and time ----

bool inMainThread() { return syscall(SYS_gettid) == getpid(); }
uint64_t ticks() { return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
double exactSeconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static std::string environment(const char* name) { const char* v = std::getenv(name); return v ? v : ""; }
bool inEnvironment(const char* name) { return std::getenv(name) != nullptr; }

// ---- The main loop ----

namespace {

std::mutex g_mutex; // for what follows
std::deque<std::function<void()>> g_work;
struct Timer { double each, due; std::function<void()> what; };
std::list<std::weak_ptr<Timer>> g_timers;

int news() { static const int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); return fd; } // also used before main()
void wake() { const uint64_t one = 1; if (write(news(), &one, sizeof one) < 0) {} } // it is full only if it is awake anyway

std::vector<std::function<bool()>> g_idle; // main thread only

void step() { // waits for something to do, and does it
    std::function<void()> what;
    std::vector<std::shared_ptr<Timer>> due;
    double next = -1;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const double now = exactSeconds();
        for (auto at = g_timers.begin(); at != g_timers.end();) {
            const auto t = at->lock();
            if (!t) { at = g_timers.erase(at); continue; }
            if (t->due <= now) { t->due = std::max(t->due + t->each, now); due.push_back(t); }
            if (next < 0 || t->due < next) next = t->due;
            ++at;
        }
        if (!g_work.empty()) { what = std::move(g_work.front()); g_work.pop_front(); }
        next = next < 0 ? -1 : std::max(0.0, next - now);
    }
    for (auto& t : due) t->what();
    if (what) what();
    else if (due.empty()) {
        pollfd p = {news(), POLLIN, 0};
        poll(&p, 1, next < 0 ? -1 : int(std::min(next * 1000 + 1, 1e9)));
        uint64_t count;
        if (read(news(), &count, sizeof count) < 0) {}
        return;
    }
    for (size_t i = 0; i < g_idle.size();) { // one may add others, or run this loop itself
        auto one = std::move(g_idle[i]);
        g_idle.erase(g_idle.begin() + ptrdiff_t(i));
        if (!one()) { i = std::min(i, g_idle.size()); g_idle.insert(g_idle.begin() + ptrdiff_t(i), std::move(one)); ++i; }
    }
}

} // namespace

void postToMain(std::function<void()> what) {
    { std::lock_guard<std::mutex> lock(g_mutex); g_work.push_back(std::move(what)); }
    wake();
}
bool postAndWait(std::function<void()> what, int milliseconds) {
    const auto done = std::make_shared<std::promise<void>>();
    auto over = done->get_future();
    postToMain([what = std::move(what), done] { what(); done->set_value(); });
    return over.wait_for(std::chrono::milliseconds(milliseconds)) == std::future_status::ready;
}
bool pumpUntil(const std::function<bool()>& done) {
    while (!done()) step();
    return true;
}
std::shared_ptr<void> addTimer(double seconds, std::function<void()> what) {
    const auto t = std::make_shared<Timer>(Timer{std::max(seconds, 0.001), exactSeconds() + seconds, std::move(what)});
    { std::lock_guard<std::mutex> lock(g_mutex); g_timers.push_back(t); }
    wake();
    return t;
}
void everySecond(void (*what)()) { static const auto timer = addTimer(1, what); }
void whenIdle(std::function<bool()> what) { g_idle.push_back(std::move(what)); wake(); }
fb2k::hwnd_t mainWindow() { return nullptr; }
void endProcess(int code) { _exit(code); }

// ---- Commands of components, during which windows may open ----

static int g_opening = 0, g_talking = 0;
struct Opening::State {
    const uint32_t before = lastDialog();
    const Talking talking;
    State() { ++g_opening; }
    ~State() { --g_opening; }
};
Opening::Opening() : state_(std::make_shared<State>()) {}
void Opening::finish(std::function<void()> then) {
    whenIdle([state = state_, then = std::move(then)] {
        if (dialogsSince(state->before) || workInBackground() || callbacksWait() || tagsWait()) return false;
        then();
        return true;
    });
}
Talking::Talking() { ++g_talking; }
Talking::~Talking() { --g_talking; }
bool someoneTalks() { return g_talking > 0; }
void chainChanged() {
    fb2k::inMainThread([] {
        dsp_chain_config_impl now;
        dsp_config_manager::get()->get_core_settings(now);
        for (auto c : dsp_config_callback::enumerate()) {
            try { c->on_core_settings_change(now); } catch (std::exception const& e) { fprintf(stderr, "listener for DSPs: %s\n", e.what()); }
        }
    });
}
void soundCame(bool) {}
bool filmRuns() { return false; }

// ---- Pipes ----

static int g_in = -1, g_out = -1;
bool readPipe(void* to, size_t size) {
    for (auto p = static_cast<uint8_t*>(to); size;) {
        const ssize_t n = read(g_in, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= size_t(n);
    }
    return true;
}
bool writePipe(const void* from, size_t size) {
    for (auto p = static_cast<const uint8_t*>(from); size;) {
        const ssize_t n = write(g_out, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= size_t(n);
    }
    return true;
}

// ---- Settings ----

const char* const kSettingsFile = "native.config";
static std::string settingsFolder() { // empty, or ends in a slash
    static const std::string folder = [] {
        std::string path = environment("LUVAR_COMPONENT_SETTINGS");
        while (path.size() > 1 && path.back() == '/') path.pop_back();
        return path.empty() || path[0] != '/' ? "" : path + "/";
    }();
    return folder;
}
static std::string settingsPath(const std::string& name) { return settingsFolder() + (name == kSettingsFile ? "" : "native-") + name; } // older components: the worker for Wine may have the same one
static void makeFolder(const std::string& path) { // and those above it
    for (size_t at = 1; at != std::string::npos;) { at = path.find('/', at + 1); mkdir(path.substr(0, at).c_str(), 0700); }
}
static std::string whatFailed() { return std::generic_category().message(errno); }
bool keepsSettings() { return !settingsFolder().empty(); }
Bytes readSettings(const std::string& name) {
    Bytes out;
    const int fd = keepsSettings() ? open(settingsPath(name).c_str(), O_RDONLY | O_CLOEXEC) : -1;
    if (fd < 0) return out;
    uint8_t part[65536];
    for (ssize_t n; (n = read(fd, part, sizeof part)) > 0 || (n < 0 && errno == EINTR);) if (n > 0) out.insert(out.end(), part, part + n);
    close(fd);
    return out;
}
bool writeSettings(const std::string& name, const Bytes& data) {
    const std::string path = settingsPath(name), temporary = path + ".new";
    const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool ok = fd >= 0;
    for (size_t done = 0; ok && done < data.size();) {
        const ssize_t n = write(fd, data.data() + done, data.size() - done);
        if (n > 0) done += size_t(n); else ok = n < 0 && errno == EINTR;
    }
    if (ok) ok = !fsync(fd); // or a power cut could leave an empty file in its place
    if (ok) ok = !rename(temporary.c_str(), path.c_str());
    if (!ok) fprintf(stderr, "cannot save component settings: %s\n", whatFailed().c_str());
    if (fd >= 0) close(fd);
    return ok;
}
void tidyMemory() { malloc_trim(0); }
SettingsLock::SettingsLock() {
    makeFolder(settingsFolder().substr(0, settingsFolder().size() - 1));
    const int fd = open(settingsPath("lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return;
    for (const uint64_t until = ticks() + 5000; flock(fd, LOCK_EX | LOCK_NB) && ticks() < until;) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    held_ = reinterpret_cast<void*>(intptr_t(fd) + 1);
}
SettingsLock::~SettingsLock() { if (held_) close(int(reinterpret_cast<intptr_t>(held_) - 1)); }
std::string profileFolder() {
    std::string folder = settingsFolder() + "native-profile";
    if (!keepsSettings()) { // one that nobody else could have prepared
        std::string passing = environment("TMPDIR");
        if (passing.empty() || passing[0] != '/') passing = "/tmp";
        folder = passing + "/luvar-components-XXXXXX";
        if (!mkdtemp(folder.data())) fprintf(stderr, "cannot make a folder for components: %s\n", whatFailed().c_str());
        static std::string made; // goes with the process if it is empty
        made = folder;
        std::atexit([] { rmdir(made.c_str()); });
    } else makeFolder(folder);
    return "file://" + folder;
}

// ---- Components ----

namespace {

// For the line that says which component crashed. Written before a component runs, read by a signal handler
struct Loaded { uintptr_t from, to; char name[64]; };
Loaded g_loaded[64];
std::atomic<size_t> g_loadedCount{0};
std::string nameOf(const std::string& path) { return path.substr(path.rfind('/') + 1); }
void remember(void* handle, const std::string& path) {
    link_map* map = nullptr;
    const size_t n = g_loadedCount;
    if (n >= std::size(g_loaded) || dlinfo(handle, RTLD_DI_LINKMAP, &map) || !map) return;
    struct Search { uintptr_t base; Loaded* to; } s = {uintptr_t(map->l_addr), &g_loaded[n]};
    dl_iterate_phdr([](dl_phdr_info* i, size_t, void* p) {
        auto& s = *static_cast<Search*>(p);
        if (i->dlpi_addr != s.base) return 0;
        s.to->from = UINTPTR_MAX;
        for (int k = 0; k < i->dlpi_phnum; ++k) {
            const auto& h = i->dlpi_phdr[k];
            if (h.p_type != PT_LOAD) continue;
            s.to->from = std::min(s.to->from, uintptr_t(i->dlpi_addr + h.p_vaddr));
            s.to->to = std::max(s.to->to, uintptr_t(i->dlpi_addr + h.p_vaddr + h.p_memsz));
        }
        return 1;
    }, &s);
    snprintf(g_loaded[n].name, sizeof g_loaded[n].name, "%s", nameOf(path).c_str());
    g_loadedCount = n + 1;
}
const Loaded* componentAt(uintptr_t address) {
    for (size_t i = 0; i < g_loadedCount; ++i) if (address >= g_loaded[i].from && address < g_loaded[i].to) return &g_loaded[i];
    return nullptr;
}

} // namespace

foobar2000_client* openModule(const std::string& path, foobar2000_api* api) {
    if (path.empty() || path[0] != '/') throw RequestError("cannot load component: not a whole path");
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) { const char* why = dlerror(); throw RequestError(std::string("cannot load component: ") + (why ? why : "unknown reason")); }
    using GetInterface = foobar2000_client*(foobar2000_api*, void*);
    const auto get = reinterpret_cast<GetInterface*>(dlsym(handle, "foobar2000_get_interface"));
    if (!get) { dlclose(handle); throw RequestError("not an audio component"); }
    remember(handle, path);
    const auto client = get(api, handle);
    readDescription(path, client);
    return client;
}
foobar2000_client* ownServices(foobar2000_api* api) { return foobar2000_get_interface(api, nullptr); }
bool runGuarded(bool (*what)(void*), void* with, bool) { return what(with); } // memory may be damaged after a crash, so it is the end

TimeLimit::TimeLimit(int seconds) : over_(timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK)) { // stays readable, as nobody reads it
    itimerspec t = {};
    t.it_value.tv_sec = seconds;
    timerfd_settime(over_, 0, &t, nullptr);
}
TimeLimit::~TimeLimit() { close(over_); }
bool TimeLimit::is_aborting() const { pollfd p = {over_, POLLIN, 0}; return poll(&p, 1, 0) > 0; }

// ---- Crashes ----

namespace {

const char* nameOfSignal(int s) {
    switch (s) {
    case SIGSEGV: return "SIGSEGV (it used memory that is not there)";
    case SIGBUS: return "SIGBUS (it used memory that is not there)";
    case SIGFPE: return "SIGFPE (it divided by zero)";
    case SIGILL: return "SIGILL (it ran into what is no code)";
    case SIGABRT: return "SIGABRT (it gave up)";
    case SIGTRAP: return "SIGTRAP (it gave up)";
    default: return "a signal";
    }
}
uintptr_t placeIn(const void* context) {
    const auto& c = static_cast<const ucontext_t*>(context)->uc_mcontext;
#if defined(__x86_64__)
    return uintptr_t(c.gregs[REG_RIP]);
#elif defined(__aarch64__)
    return uintptr_t(c.pc);
#else
    (void)c;
    return 0;
#endif
}
void onCrash(int which, siginfo_t*, void* context) {
    static std::atomic<bool> crashed{false};
    if (crashed.exchange(true)) { // in here, or another thread at the same time, which may be about to tell more
        alarm(2);
        for (;;) pause();
    }
    signal(SIGALRM, SIG_DFL);
    alarm(3); // the memory may be damaged so much that this hangs
    void* calls[48];
    const int n = backtrace(calls, int(std::size(calls)));
    const Loaded* guilty = componentAt(placeIn(context));
    uintptr_t at = placeIn(context);
    for (int i = 0; i < n && !guilty; ++i) if ((guilty = componentAt(uintptr_t(calls[i])))) at = uintptr_t(calls[i]);
    char line[1024];
    size_t used = 0;
    const auto add = [&](auto... all) { // the lines only have to be readable, so a long one is cut
        const int more = snprintf(line + used, sizeof line - used, all...);
        used = std::min(used + size_t(std::max(more, 0)), sizeof line - 1);
    };
    if (guilty) add("luvar-host: %s crashed: %s at %s+0x%zx\n", guilty->name, nameOfSignal(which), guilty->name, size_t(at - guilty->from));
    else if (g_loadedCount) add("luvar-host: crashed: %s at 0x%zx, with %s%s\n", nameOfSignal(which), size_t(at), g_loaded[0].name, g_loadedCount > 1 ? " and others" : "");
    else add("luvar-host: crashed: %s at 0x%zx\n", nameOfSignal(which), size_t(at));
    add("%s", "luvar-host: called by");
    int told = 0;
    for (int i = 0; i < n && told < 12; ++i) if (const Loaded* l = componentAt(uintptr_t(calls[i]))) { add("%s%s+0x%zx", told++ ? " < " : " ", l->name, size_t(uintptr_t(calls[i]) - l->from)); }
    add("%c", '\n');
    if (const GUID g = lastMissing(); g != pfc::guid_null) // the likeliest reason: many components do not expect that the player lacks something
        add("luvar-host: what a component asked for last, and is not here: %08X-%04X-%04X-%02X%02X%02X%02X%02X%02X%02X%02X\n", unsigned(g.Data1), g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    if (write(STDERR_FILENO, line, used) < 0) {}
    _exit(which == SIGABRT ? 71 : 70);
}

void useStackForCrashes() { // of its own, as the usual one may be what is full
    constexpr size_t kSize = 64 * 1024;
    struct Stack {
        std::unique_ptr<char[]> memory{new char[kSize]};
        ~Stack() { stack_t off = {}; off.ss_flags = SS_DISABLE; sigaltstack(&off, nullptr); }
    };
    static thread_local Stack stack;
    stack_t s = {};
    s.ss_sp = stack.memory.get();
    s.ss_size = kSize;
    sigaltstack(&s, nullptr);
}

} // namespace

void beginThread() { useStackForCrashes(); }

int main() {
    mallopt(M_ARENA_MAX, 2); // as in the player: each thread would get its own store of memory, most of it unused
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
    // Keep the pipes of the protocol private, so a component that prints or reads cannot corrupt them
    g_in = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
    g_out = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
    const int nothing = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (g_in < 0 || g_out < 0 || nothing < 0 || dup2(nothing, STDIN_FILENO) < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) return 1;
    close(nothing);
    setvbuf(stdout, nullptr, _IOLBF, 0);
    setvbuf(stderr, nullptr, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN); // the player is gone, which the thread that reads sees
    void* first[1];
    backtrace(first, 1); // loads what it needs, which must not happen in a crash
    useStackForCrashes();
    struct sigaction on = {};
    on.sa_sigaction = onCrash;
    on.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (const int s : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP}) sigaction(s, &on, nullptr);

    startWorker();
    for (;;) step();
}
