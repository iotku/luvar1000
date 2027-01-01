#include "worker_client.h"
#include "loaded_files.h"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <set>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace lv::bridge {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kNoTimeout = std::chrono::milliseconds::max();
constexpr auto kQuitGrace = std::chrono::milliseconds(2000);

void closeFd(int& fd) {
    if (fd >= 0) ::close(fd);
    fd = -1;
}

bool hasExited(pid_t pid) {
    siginfo_t info{};
    return waitid(P_PID, id_t(pid), &info, WEXITED | WNOHANG | WNOWAIT) != 0 || info.si_pid == pid;
}

// Wine cannot open files with non-ASCII names unless the locale uses UTF-8.
bool localeIsUtf8() {
    for (const char* name : {"LC_ALL", "LC_CTYPE", "LANG"}) {
        const char* value = std::getenv(name);
        if (value && *value) return strcasestr(value, "utf-8") || strcasestr(value, "utf8");
    }
    return false;
}

std::mutex g_environment;

std::vector<std::string> childEnvironment(const std::string& prefix) { // empty: it is no program for Wine
    std::lock_guard lock(g_environment);
    std::vector<std::string> env;
    if (prefix.empty()) {
        for (char** e = environ; *e; ++e) env.emplace_back(*e);
        return env;
    }
    const bool utf8 = localeIsUtf8();
    for (char** e = environ; *e; ++e) {
        // Meant for the user's other Wine programs. WINEARCH=win32 would rule out 64-bit components.
        if (!std::strncmp(*e, "WINEPREFIX=", 11) || !std::strncmp(*e, "WINEARCH=", 9)) continue;
        if (!utf8 && !std::strncmp(*e, "LC_ALL=", 7)) continue;
        env.emplace_back(*e);
    }
    if (!utf8) env.push_back("LC_ALL=C.UTF-8");
    env.push_back("WINEPREFIX=" + prefix);
    if (!std::getenv("WINEDEBUG")) env.push_back("WINEDEBUG=-all");
    // A new prefix would otherwise wait on a dialog offering to install Mono or Gecko.
    if (!std::getenv("WINEDLLOVERRIDES")) env.push_back("WINEDLLOVERRIDES=mscoree=;mshtml=");
    return env;
}

std::vector<char*> pointers(std::vector<std::string>& v) {
    std::vector<char*> p;
    for (auto& s : v) p.push_back(s.data());
    p.push_back(nullptr);
    return p;
}

} // namespace

void setEnvironment(const char* name, const char* value) {
    std::lock_guard lock(g_environment);
    if (value) ::setenv(name, value, 1);
    else ::unsetenv(name);
}

std::string defaultWinePrefix() {
    auto env = [](const char* name) { const char* v = std::getenv(name); return std::string(v ? v : ""); };
    if (auto p = env("LUVAR_WINEPREFIX"); !p.empty()) return std::filesystem::absolute(p).string();
    if (auto d = env("XDG_DATA_HOME"); d.starts_with('/')) return d + "/" APP_NAME "/wine";
    if (auto h = env("HOME"); !h.empty()) return h + "/.local/share/" APP_NAME "/wine";
    throw WorkerGone("cannot choose a Wine prefix: HOME is not set");
}

std::string toWinePath(const std::string& unixPath) {
    if (!unixPath.empty() && unixPath[0] != '/' && unixPath.find("://") != unixPath.npos) return unixPath;
    std::string s = "Z:" + unixPath;
    for (char& c : s) if (c == '/') c = '\\';
    return s;
}

std::string WorkerClient::path(const std::string& given) const { return !opt_.native && given.starts_with('/') ? toWinePath(given) : given; }
TrackData WorkerClient::path(TrackData track) const {
    track.path = path(track.path);
    return track;
}

// The colours, the screen, and who is to know them
struct Look {
    std::mutex mutex;
    Colours colours;
    std::optional<Screen> screen;
    std::set<WorkerClient*> workers;
};
static Look& look() { static Look l; return l; }

void setColours(const Colours& colours) {
    std::lock_guard l(look().mutex);
    if (look().colours == colours) return;
    look().colours = colours;
    for (auto* w : look().workers) w->sendColours(colours);
}
void WorkerClient::sendColours(const Colours& colours) {
    if (!alive()) return;
    Writer w;
    put(w, colours);
    if (const std::string problem = write(Msg::SetColours, 0, w.data); !problem.empty()) fail(problem);
}

void setScreen(const Screen& screen) {
    std::lock_guard l(look().mutex);
    if (look().screen == screen) return;
    look().screen = screen;
    for (auto* w : look().workers) w->sendScreen(screen);
}
void WorkerClient::sendScreen(const Screen& screen) {
    if (!alive()) return;
    Writer w;
    put(w, screen);
    if (const std::string problem = write(Msg::SetScreen, 0, w.data); !problem.empty()) fail(problem);
}

WorkerClient::WorkerClient(WorkerOptions options, PresetCallback cb, CommandCallback onCommand, PageCallbacks pages, SwitchCallback onSwitched, QuestionCallback onQuestion, ViewCallback onView)
    : opt_(std::move(options)), onPreset_(std::move(cb)), onCommand_(std::move(onCommand)), pages_(std::move(pages)), onSwitched_(std::move(onSwitched)), onQuestion_(std::move(onQuestion)), onView_(std::move(onView)) {
    // A dead worker must surface as a write error, not kill the player.
    struct sigaction sa{};
    if (sigaction(SIGPIPE, nullptr, &sa) == 0 && sa.sa_handler == SIG_DFL) std::signal(SIGPIPE, SIG_IGN);

    spawn();
    reader_ = std::thread([this] { readLoop(); });
    try {
        Writer w;
        w.u32(kVersion);
        Bytes b = call(Msg::Hello, w.data, Msg::Hello, opt_.startTimeout);
        Reader r(b);
        uint32_t version = r.u32();
        bits_ = r.u32();
        ident_ = r.str();
        if (version != kVersion) throw WorkerGone("the component worker is " + std::string(version < kVersion ? "older" : "newer") + " than the player; build it again" + (opt_.native ? "" : " with tools/build-worker.sh"));
    } catch (const ProtocolError& e) {
        shutdown();
        throw WorkerGone(std::string("bad handshake: ") + e.what());
    } catch (...) {
        shutdown();
        throw;
    }
    std::lock_guard l(look().mutex);
    look().workers.insert(this);
    if (!look().colours.system.empty()) sendColours(look().colours);
    if (look().screen) sendScreen(*look().screen);
}

WorkerClient::~WorkerClient() {
    { std::lock_guard l(look().mutex); look().workers.erase(this); }
    shutdown();
}

void WorkerClient::spawn() {
    if (opt_.command.empty()) throw WorkerGone("no worker command");
    // Wine creates the prefix itself, but not the directories above it.
    const std::string prefix = opt_.native ? "" : opt_.winePrefix.empty() ? defaultWinePrefix() : opt_.winePrefix;
    const auto parent = std::filesystem::path(prefix).parent_path();
    std::error_code ec;
    if (!opt_.native) std::filesystem::create_directories(parent, ec);
    if (ec) throw WorkerGone("cannot create " + parent.string() + ": " + ec.message());
    int toChild[2], fromChild[2];
    if (pipe2(toChild, O_CLOEXEC)) throw WorkerGone("pipe failed");
    if (pipe2(fromChild, O_CLOEXEC)) {
        ::close(toChild[0]); ::close(toChild[1]);
        throw WorkerGone("pipe failed");
    }

    posix_spawn_file_actions_t files;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&files);
    posix_spawnattr_init(&attr);
    posix_spawn_file_actions_adddup2(&files, toChild[0], 0);
    posix_spawn_file_actions_adddup2(&files, fromChild[1], 1);
    if (!opt_.workingDir.empty()) posix_spawn_file_actions_addchdir_np(&files, opt_.workingDir.c_str());
    // Own session, so the whole worker process group can be killed. Restore SIGPIPE too.
    sigset_t defaults;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGDEF);

    auto argv = opt_.command;
    auto env = childEnvironment(prefix);
    if (!opt_.settingsFolder.empty()) {
        std::filesystem::create_directories(opt_.settingsFolder, ec); // if that fails, the worker says so when it saves
        std::erase_if(env, [](auto& v) { return v.starts_with("LUVAR_COMPONENT_SETTINGS="); });
        env.push_back("LUVAR_COMPONENT_SETTINGS=" + opt_.settingsFolder);
    }
    int rc = posix_spawnp(&pid_, argv[0].c_str(), &files, &attr, pointers(argv).data(), pointers(env).data());
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attr);
    ::close(toChild[0]);
    ::close(fromChild[1]);
    in_ = toChild[1];
    out_ = fromChild[0];
    if (rc) {
        pid_ = -1;
        closeFd(in_); closeFd(out_);
        throw WorkerGone("cannot start " + opt_.command[0] + ": " + std::strerror(rc));
    }
    fcntl(in_, F_SETFL, fcntl(in_, F_GETFL) | O_NONBLOCK);
}

static std::vector<std::string> strings(Reader& r) {
    std::vector<std::string> out(r.count(4));
    for (auto& s : out) s = r.str();
    return out;
}

void WorkerClient::readLoop() {
    auto readAll = [&](void* p, size_t n) {
        auto b = static_cast<uint8_t*>(p);
        while (n) {
            pollfd f{out_, POLLIN, 0};
            int rc = poll(&f, 1, 250);
            if (rc < 0 && errno != EINTR) throw WorkerGone("poll failed");
            // The Wine server can hold the pipe open briefly after the worker dies.
            if (rc == 0 && hasExited(pid_)) throw WorkerGone("worker exited");
            if (rc <= 0) continue;
            ssize_t got = ::read(out_, b, n);
            if (got == 0) throw WorkerGone("worker closed its pipe");
            if (got < 0) {
                if (errno == EINTR) continue;
                throw WorkerGone("read failed");
            }
            b += got; n -= size_t(got);
        }
    };
    try {
        for (;;) {
            Header h;
            readAll(&h, sizeof h);
            checkHeader(h);
            if (h.id == 0 && Msg(h.type) == Msg::FilmDrawn && pages_.film) { // many and large, so right to where they belong
                uint32_t about[5];
                if (h.size < sizeof about) throw ProtocolError("truncated payload");
                readAll(about, sizeof about);
                if (about[4] != h.size - sizeof about) throw ProtocolError("a picture of a film has the wrong size");
                FilmPicture p{about[0], about[1], about[2], about[3], Bytes(about[4]), {}};
                readAll(p.pixels.data(), p.pixels.size());
                check(p);
                if (p.place) {
                    std::lock_guard l(filmMutex_);
                    if (!filmPlaces_ || p.width != filmWidth_ || p.height != filmHeight_) throw ProtocolError("a picture of a film is in the wrong place");
                    p.there = {filmPlaces_, filmPlaces_.get() + size_t(p.place - 1) * p.width * p.height * 4};
                }
                pages_.film(std::move(p));
                continue;
            }
            Bytes payload(h.size);
            readAll(payload.data(), payload.size());
            if (h.id == 0) {
                if (Msg(h.type) == Msg::PresetChanged && onPreset_) {
                    Reader r(payload);
                    uint32_t stage = r.u32();
                    startsDsps_ = true;
                    onPreset_(stage, r.blob());
                }
                if (Msg(h.type) == Msg::Command && onCommand_) {
                    Reader r(payload);
                    PlayerCommand c;
                    get(r, c);
                    onCommand_(std::move(c));
                }
                if (Msg(h.type) == Msg::Picture && pages_.picture) {
                    Reader r(payload);
                    PagePicture p;
                    get(r, p);
                    if (p.place) {
                        std::lock_guard l(filmMutex_);
                        if (p.file < panelFile_) continue; // it has another size by now
                        if (!panel_.data || p.file != panelFile_ || p.width != panelWidth_ || p.height != panelHeight_) throw ProtocolError("a picture of a panel is in the wrong place");
                        panel_.remove();
                        p.there = {panel_.data, panel_.data.get() + size_t(p.place - 1) * p.width * p.height * 4};
                    }
                    pages_.picture(std::move(p));
                }
                if (Msg(h.type) == Msg::Choices && pages_.choices) {
                    Reader r(payload);
                    PageChoices c;
                    c.page = r.u32();
                    for (int32_t* v : {&c.x, &c.y, &c.width, &c.current}) *v = int32_t(r.u32());
                    c.names = strings(r);
                    pages_.choices(std::move(c));
                }
                if (Msg(h.type) == Msg::Menu && pages_.menu) {
                    Reader r(payload);
                    PageMenu m;
                    get(r, m);
                    pages_.menu(std::move(m));
                }
                if (Msg(h.type) == Msg::PanelChanged && pages_.changed) pages_.changed(Reader(payload).blob());
                if (Msg(h.type) == Msg::Typing && pages_.typing) pages_.typing(Reader(payload).u32() != 0);
                if (Msg(h.type) == Msg::StageSwitched && onSwitched_) {
                    Reader r(payload);
                    const uint32_t stage = r.u32();
                    startsDsps_ = true;
                    onSwitched_(stage, r.u32() != 0);
                }
                if (Msg(h.type) == Msg::Question) {
                    Reader r(payload);
                    SourceQuestion q;
                    get(r, q);
                    if (onQuestion_) onQuestion_(std::move(q));
                    else if (q.kind != SourceQuestion::Close) { // or it would wait forever
                        SourceAnswer a;
                        a.number = q.number;
                        a.problem = "unsupported kind of file";
                        answer(a);
                    }
                }
                if (Msg(h.type) == Msg::View && onView_) {
                    Reader r(payload);
                    ViewEvent e;
                    get(r, e);
                    r.end();
                    {
                        std::lock_guard lock(mutex_);
                        if (e.kind == ViewEvent::Dialog) views_.insert(e.view);
                        if (e.kind == ViewEvent::Closed) views_.erase(e.view);
                    }
                    onView_(std::move(e));
                }
                if (Msg(h.type) == Msg::Copied && pages_.copied) pages_.copied(Reader(payload).str());
                continue;
            }
            std::lock_guard lock(mutex_);
            if (Msg(h.type) == Msg::ViewOpened) views_.insert(Reader(payload).u32());
            if (unwanted_.erase(h.id)) continue;
            auto it = pending_.find(h.id);
            if (it == pending_.end()) throw WorkerGone("reply to an unknown request");
            it->second->reply = std::make_unique<Reply>(Reply{Msg(h.type), std::move(payload)});
            it->second->cv.notify_one();
        }
    } catch (const std::exception& e) {
        fail(e.what());
    }
    if (!onView_) return;
    std::string why;
    std::set<uint32_t> left;
    {
        std::lock_guard lock(mutex_);
        if (!closing_) why = dead_;
        left.swap(views_);
    }
    for (const uint32_t view : left) { // nobody else would say so
        ViewEvent e;
        e.view = view;
        e.kind = ViewEvent::Closed;
        e.problem = why;
        onView_(std::move(e));
    }
}

void WorkerClient::fail(const std::string& why) {
    std::lock_guard lock(mutex_);
    if (dead_.empty()) {
        dead_ = why.empty() ? "worker failed" : why;
        ended_ = Clock::now();
        if (pid_ > 0) ::kill(-pid_, SIGKILL);
    }
    for (auto& [id, p] : pending_) p->cv.notify_one();
}

void WorkerClient::shutdown() {
    closing_ = true;
    if (alive()) {
        // Ask politely, without waiting on a pipe that may be full.
        Header h = makeHeader(Msg::Quit, 0, 0);
        std::unique_lock lock(writeMutex_, std::try_to_lock);
        if (lock && ::write(in_, &h, sizeof h) == ssize_t(sizeof h)) {
            auto end = Clock::now() + kQuitGrace;
            while (Clock::now() < end && !hasExited(pid_)) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    fail("closed");
    if (reader_.joinable()) reader_.join();
    if (pid_ > 0) {
        while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {}
        pid_ = -1;
    }
    closeFd(in_); closeFd(out_);
}

Clock::time_point WorkerClient::ended() const {
    std::lock_guard lock(mutex_);
    return ended_;
}
bool WorkerClient::alive() const {
    std::lock_guard lock(mutex_);
    return dead_.empty();
}

std::string WorkerClient::write(Msg type, uint32_t id, const Bytes& payload) {
    const Header h = makeHeader(type, id, payload.size());
    Bytes frame(sizeof h + payload.size());
    std::memcpy(frame.data(), &h, sizeof h);
    if (!payload.empty()) std::memcpy(frame.data() + sizeof h, payload.data(), payload.size());

    std::lock_guard lock(writeMutex_);
    size_t done = 0;
    // Writes always have a limit: a worker that stops reading is hung.
    const auto end = Clock::now() + opt_.callTimeout;
    while (done < frame.size()) {
        const ssize_t n = ::write(in_, frame.data() + done, frame.size() - done);
        if (n > 0) { done += size_t(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno != EAGAIN) return "worker closed its input";
        if (Clock::now() >= end) return "worker stopped reading";
        pollfd f{in_, POLLOUT, 0};
        poll(&f, 1, 100);
        if (!alive()) return "worker exited";
    }
    return "";
}

Bytes WorkerClient::call(Msg type, const Bytes& payload, Msg expected, std::chrono::milliseconds timeout, const std::function<bool()>& unwanted) {
    const auto deadline = timeout == kNoTimeout ? Clock::time_point::max() : Clock::now() + timeout;
    Pending pending;
    uint32_t id;
    {
        std::lock_guard lock(mutex_);
        if (!dead_.empty()) throw WorkerGone(dead_);
        do id = nextId_++; while (id == 0 || pending_.count(id) || unwanted_.count(id));
        pending_[id] = &pending;
    }

    std::string writeError;
    try {
        writeError = write(type, id, payload);
    } catch (...) {
        std::lock_guard lock(mutex_);
        pending_.erase(id);
        throw;
    }
    if (!writeError.empty()) fail(writeError);

    bool timedOut = false, dropped = false;
    std::unique_ptr<Reply> reply;
    std::string dead;
    {
        std::unique_lock lock(mutex_);
        auto ready = [&] { return pending.reply || !dead_.empty(); };
        if (unwanted) {
            while (!dropped && !pending.cv.wait_for(lock, std::chrono::milliseconds(50), ready)) dropped = unwanted();
            if (dropped) unwanted_.insert(id);
        } else if (timeout == kNoTimeout) pending.cv.wait(lock, ready);
        else timedOut = !pending.cv.wait_until(lock, deadline, ready);
        pending_.erase(id);
        reply = std::move(pending.reply);
        dead = dead_;
    }
    if (dropped) return {};
    if (timedOut) {
        fail("worker did not answer in time");
        throw WorkerGone("worker did not answer in time");
    }
    if (!reply) throw WorkerGone(dead);
    if (reply->type == Msg::Error) {
        Reader r(reply->payload);
        throw WorkerError(r.str());
    }
    if (reply->type != expected) {
        fail("unexpected reply type");
        throw WorkerGone("unexpected reply type");
    }
    return std::move(reply->payload);
}

static std::string readGuid(Reader& r) {
    uint8_t guid[kGuidSize];
    r.raw(guid, sizeof guid);
    std::string hex;
    for (uint8_t g : guid) { hex += "0123456789abcdef"[g >> 4]; hex += "0123456789abcdef"[g & 15]; }
    return hex;
}

std::vector<DspInfo> WorkerClient::listDsps(const std::string& component) {
    Writer w;
    w.str(path(component));
    const auto alone = freeFiles(); // some start for their default preset
    Bytes b = call(Msg::ListDsps, w.data, Msg::DspList, opt_.callTimeout);
    Reader r(b);
    std::vector<DspInfo> list(r.count(kGuidSize + 12));
    for (auto& d : list) {
        d.guid = readGuid(r);
        d.path = component;
        d.name = r.str();
        d.hasConfig = r.u32() != 0;
        d.defaultPreset = r.blob();
    }
    return list;
}

void WorkerClient::setChain(const std::vector<Stage>& stages) {
    Writer w;
    w.u32(uint32_t(stages.size()));
    for (const auto& s : stages) { w.str(path(s.path)); w.blob(s.preset); w.u32(s.off); }
    const auto alone = freeFiles(); // it loads the components
    call(Msg::SetChain, w.data, Msg::Ok, opt_.callTimeout);
    startsDsps_ = true;
}

static ProcessResult parseAudio(const Bytes& b) {
    Reader r(b);
    ProcessResult out;
    out.latency = r.f64();
    out.chunks = r.chunks();
    r.end();
    return out;
}

ProcessResult WorkerClient::process(const std::vector<Chunk>& in, uint32_t flags) {
    Writer w;
    w.u32(flags);
    w.chunks(in);
    std::unique_lock<std::mutex> alone;
    if (startsDsps_.exchange(false)) alone = freeFiles(); // with this block
    return parseAudio(call(Msg::Process, w.data, Msg::Audio, opt_.callTimeout));
}

void WorkerClient::reset() {
    call(Msg::Reset, {}, Msg::Ok, opt_.callTimeout);
    startsDsps_ = true;
}

static Bytes parsePreset(const Bytes& b) {
    Reader r(b);
    r.u32();
    return r.blob();
}

Bytes WorkerClient::preset(uint32_t stage) {
    Writer w;
    w.u32(stage);
    return parsePreset(call(Msg::GetPreset, w.data, Msg::Preset, opt_.callTimeout));
}

void WorkerClient::setPreset(uint32_t stage, const Bytes& preset) {
    Writer w;
    w.u32(stage);
    w.blob(preset);
    call(Msg::SetPreset, w.data, Msg::Ok, opt_.callTimeout);
    startsDsps_ = true;
}

// One worker at a time, as long as the caller has the lock, so that each finds its files free
std::unique_lock<std::mutex> WorkerClient::freeFiles() {
    if (opt_.native) return {}; // only Wine keeps them from others
    static std::mutex starting;
    std::unique_lock lock(starting);
    freeLoadedFiles(opt_.winePrefix.empty() ? defaultWinePrefix() : opt_.winePrefix, pid_);
    return lock;
}

Bytes WorkerClient::configure(uint32_t stage) {
    freeFiles(); // the window may be what starts the DSP, if nothing has played yet
    Writer w;
    w.u32(stage);
    return parsePreset(call(Msg::Configure, w.data, Msg::Preset, kNoTimeout));
}

void WorkerClient::raiseWindow(uint32_t stage, uint32_t page) {
    Writer w;
    w.u32(stage); w.u32(page);
    call(Msg::RaiseWindow, w.data, Msg::Ok, opt_.callTimeout);
}
void WorkerClient::closeWindow(uint32_t stage) {
    Writer w;
    w.u32(stage);
    call(Msg::CloseWindow, w.data, Msg::Ok, opt_.callTimeout);
}

std::vector<SettingsPage> WorkerClient::listSettings(const std::string& component) {
    Writer w;
    w.str(path(component));
    const Bytes b = call(Msg::ListSettings, w.data, Msg::SettingsList, opt_.callTimeout);
    Reader r(b);
    std::vector<SettingsPage> out(r.count(4));
    for (auto& p : out) p = strings(r);
    r.end();
    return out;
}
std::vector<ComponentVersion> WorkerClient::listVersions(const std::string& component) {
    Writer w;
    w.str(path(component));
    const Bytes b = call(Msg::ListVersions, w.data, Msg::VersionList, opt_.callTimeout);
    Reader r(b);
    std::vector<ComponentVersion> out(r.count(12));
    for (auto& v : out) { v.name = r.str(); v.version = r.str(); v.about = r.str(); }
    r.end();
    return out;
}

ViewerList WorkerClient::listViewers(const std::string& component) {
    Writer w;
    w.str(path(component));
    const Bytes b = call(Msg::ListViewers, w.data, Msg::ViewerList, opt_.callTimeout);
    Reader r(b);
    ViewerList out;
    out.names = strings(r);
    out.folder = r.str();
    r.end();
    return out;
}

void WorkerClient::openViewer(const std::string& component, const std::string& viewer, const std::string& title) {
    Writer w;
    w.str(path(component)); w.str(viewer); w.str(title);
    call(Msg::OpenViewer, w.data, Msg::Ok, kNoTimeout);
}

std::vector<VisualInfo> WorkerClient::listVisuals(const std::string& component) {
    Writer w;
    w.str(path(component));
    const Bytes b = call(Msg::ListVisuals, w.data, Msg::VisualList, opt_.callTimeout);
    Reader r(b);
    std::vector<VisualInfo> out(r.count(12));
    for (auto& v : out) { v.id = r.str(); v.name = r.str(); const uint32_t kind = r.u32(); v.panel = kind; v.visual = kind != 2; }
    r.end();
    return out;
}
void WorkerClient::openVisual(const std::string& component, const std::string& id) {
    Writer w;
    w.str(path(component)); w.str(id);
    call(Msg::OpenVisual, w.data, Msg::Ok, kNoTimeout);
}
// Pictures are large, and through a pipe each would be copied twice
WorkerClient::SharedFile::SharedFile(const char* kind, size_t size) {
    name = std::string("/dev/shm/luvar-") + kind + "-XXXXXX";
    const int file = size ? mkostemp(name.data(), O_CLOEXEC) : -1;
    if (file < 0) { name.clear(); return; }
    void* const all = !posix_fallocate(file, 0, off_t(size)) ? mmap(nullptr, size, PROT_READ, MAP_SHARED, file, 0) : MAP_FAILED;
    ::close(file);
    if (all == MAP_FAILED) { remove(); return; }
    data = {static_cast<const uint8_t*>(all), [size](const uint8_t* p) { munmap(const_cast<uint8_t*>(p), size); }};
}
void WorkerClient::SharedFile::remove() { if (!name.empty()) ::unlink(name.c_str()); name.clear(); }

std::string WorkerClient::newPanelFile(uint32_t width, uint32_t height) {
    SharedFile fresh("panel", width <= kMaxPage && height <= kMaxPage ? size_t(width) * height * 4 * kPanelPlaces : 0);
    std::lock_guard l(filmMutex_);
    panel_ = std::move(fresh);
    ++panelFile_;
    panelWidth_ = width;
    panelHeight_ = height;
    return path(panel_.name);
}

std::pair<uint32_t, uint32_t> WorkerClient::showPanel(const std::string& component, const std::string& id, const Bytes& settings, uint32_t width, uint32_t height) {
    std::string file;
    uint32_t number = 0;
    { std::lock_guard l(filmMutex_); number = panelShown_ ? 0 : panelFile_ + 1; } // there is one already: the worker will say so
    if (number) file = newPanelFile(width, height);
    Writer w;
    w.str(path(component)); w.str(id); w.blob(settings); w.u32(width); w.u32(height); w.str(file); w.u32(number);
    const Bytes b = call(Msg::ShowPanel, w.data, Msg::PageShown, kNoTimeout);
    { std::lock_guard l(filmMutex_); panelShown_ = true; }
    Reader r(b);
    const uint32_t least = r.u32();
    return {least, r.u32()};
}
void WorkerClient::film() {
    fcntl(out_, F_SETPIPE_SZ, 1 << 20); // pictures of many megabytes would come in very small parts. If it fails, they do
    call(Msg::Film, {}, Msg::Ok, opt_.callTimeout);
}
void WorkerClient::filmFrom(uint32_t rate, uint32_t width, uint32_t height) {
    SharedFile file("film", size_t(width) * height * 4 * kFilmPlaces); // both have it open when this returns
    if (file.data) {
        std::lock_guard<std::mutex> l(filmMutex_);
        filmPlaces_ = file.data;
        filmWidth_ = width;
        filmHeight_ = height;
    }
    Writer w;
    for (const uint32_t v : {rate, width, height}) w.u32(v);
    w.str(path(file.name));
    call(Msg::FilmFrom, w.data, Msg::Ok, opt_.callTimeout);
}
void WorkerClient::filmStep(uint32_t number, const SoundData& sound) {
    if (!alive()) return;
    Writer w;
    w.u32(number);
    put(w, sound);
    if (const std::string problem = write(Msg::FilmStep, 0, w.data); !problem.empty()) fail(problem);
}
void WorkerClient::sound(const SoundData& sound) {
    if (!alive()) return;
    Writer w;
    put(w, sound);
    if (const std::string problem = write(Msg::Sound, 0, w.data); !problem.empty()) fail(problem);
}

std::vector<TrackCommand> WorkerClient::listCommands(const std::string& component) {
    Writer w;
    w.str(path(component));
    const Bytes b = call(Msg::ListCommands, w.data, Msg::CommandList, opt_.callTimeout);
    Reader r(b);
    std::vector<TrackCommand> out(r.count(20));
    for (auto& c : out) get(r, c);
    r.end();
    return out;
}
static std::vector<MainCommand> mainCommands(const Bytes& b) {
    Reader r(b);
    std::vector<MainCommand> out;
    get(r, out);
    r.end();
    return out;
}
std::vector<MainCommand> WorkerClient::listMain(const std::string& component) {
    Writer w;
    w.str(path(component));
    return mainCommands(call(Msg::ListMain, w.data, Msg::MainList, opt_.callTimeout));
}
std::vector<MainCommand> WorkerClient::runMain(const std::string& component, const std::string& id) {
    Writer w;
    w.str(path(component)); w.str(id);
    return mainCommands(call(Msg::RunMain, w.data, Msg::MainList, kNoTimeout));
}
Writer WorkerClient::onTracks(const std::string& component, const std::string& id, const std::vector<TrackData>& tracks) const {
    Writer w;
    w.str(path(component)); w.str(id); w.u32(uint32_t(tracks.size()));
    for (auto& t : tracks) put(w, path(t));
    return w;
}
std::vector<MenuEntry> WorkerClient::listEntries(const std::string& component, const std::string& id, const std::vector<TrackData>& tracks) {
    const Writer w = onTracks(component, id, tracks);
    if (w.data.size() > kMaxPayload) throw WorkerError("these are too many tracks at once");
    const Bytes b = call(Msg::ListEntries, w.data, Msg::EntryList, kNoTimeout); // others may be at work in the same worker, so it must not end for this
    Reader r(b);
    std::vector<MenuEntry> out;
    get(r, out);
    r.end();
    return out;
}
void WorkerClient::runCommand(const std::string& component, const std::string& id, const std::vector<TrackData>& tracks, const MenuWay& way) {
    Writer w = onTracks(component, id, tracks);
    put(w, way);
    if (w.data.size() > kMaxPayload) throw WorkerError("these are too many tracks at once");
    call(Msg::RunCommand, w.data, Msg::Ok, kNoTimeout);
}
void WorkerClient::answer(const SourceAnswer& answer) {
    if (!alive()) return;
    Writer w;
    if (path(answer.track.path) != answer.track.path) {
        SourceAnswer with = answer;
        with.track.path = path(answer.track.path);
        put(w, with);
    } else put(w, answer);
    if (const std::string problem = write(Msg::Answer, 0, w.data); !problem.empty()) fail(problem);
}

void WorkerClient::answerTags(uint32_t number, TagResult result) {
    if (!alive()) return;
    Writer w;
    w.u32(number);
    w.u32(uint32_t(result));
    if (const std::string problem = write(Msg::TagsAnswered, 0, w.data); !problem.empty()) fail(problem);
}

void WorkerClient::setPlayer(const PlayerState& state) {
    if (!alive()) return;
    PlayerState with = state;
    with.track.path = path(state.track.path);
    for (auto& [i, t] : with.chosen) t.path = path(t.path);
    for (auto& l : with.lists) for (auto& [i, t] : l.addresses) t.path = path(t.path);
    Writer w;
    put(w, with);
    if (const std::string problem = write(Msg::SetPlayer, 0, w.data); !problem.empty()) fail(problem);
}

void WorkerClient::setLibrary(const LibraryPart& part) {
    if (!alive()) return;
    Writer w;
    if (opt_.native) put(w, part);
    else {
        LibraryPart with = part;
        for (auto& t : with.tracks) t.path = path(t.path);
        put(w, with);
    }
    if (const std::string problem = write(Msg::SetLibrary, 0, w.data); !problem.empty()) fail(problem);
}

bool WorkerClient::listens(const std::string& component) {
    Writer w;
    w.str(path(component));
    try { call(Msg::Listens, w.data, Msg::Ok, opt_.callTimeout); return true; }
    catch (const WorkerError&) { return false; }
}
void WorkerClient::listen(const std::string& component) {
    Writer w;
    w.str(path(component));
    call(Msg::Listen, w.data, Msg::Ok, opt_.callTimeout);
}

bool WorkerClient::listFolder(const std::string& component, const std::string& address, const std::function<void(TrackData&&)>& each, const std::function<void(size_t)>& progress) {
    for (uint32_t known = 0;;) {
        Writer w;
        w.str(path(component)); w.str(path(address)); w.u32(known);
        const Bytes b = call(Msg::ListFolder, w.data, Msg::FolderList, kNoTimeout);
        Reader r(b);
        const uint32_t total = r.u32();
        if (total == kEnd) return false;
        const uint32_t n = r.count(12);
        for (uint32_t i = 0; i < n; ++i) { TrackData t; get(r, t); each(std::move(t)); }
        r.end();
        known += n;
        if (progress) progress(known);
        if (!n || known >= total) return true;
    }
}

Bytes WorkerClient::findArtwork(const std::string& component, const std::string& address, const std::function<bool()>& unwanted) {
    Writer w;
    w.str(path(component)); w.str(path(address));
    const auto end = Clock::now() + std::chrono::seconds(20); // the worker gives up before
    const Bytes b = call(Msg::FindArtwork, w.data, Msg::Artwork, kNoTimeout, [&] { return Clock::now() > end || (unwanted && unwanted()); });
    if (b.empty()) return {};
    Reader r(b);
    Bytes picture = r.blob();
    r.end();
    return picture;
}

bool WorkerClient::plays(const std::string& component, const std::string& file) {
    Writer w;
    w.str(path(component)); w.str(path(file));
    try { call(Msg::Plays, w.data, Msg::Ok, opt_.callTimeout); return true; }
    catch (const WorkerError&) { return false; }
}

bool WorkerClient::openSettings(const std::string& component, const std::string& title, uint32_t page) {
    Writer w;
    w.str(path(component)); w.str(title); w.u32(page);
    const Bytes b = call(Msg::OpenSettings, w.data, Msg::SettingsClosed, kNoTimeout);
    return Reader(b).u32() != 0;
}

std::pair<uint32_t, uint32_t> WorkerClient::showPage(const std::string& component, uint32_t page, uint32_t width, uint32_t height) {
    Writer w;
    w.str(path(component)); w.u32(page); w.u32(width); w.u32(height);
    const Bytes b = call(Msg::ShowPage, w.data, Msg::PageShown, kNoTimeout); // it may ask something first
    Reader r(b);
    const uint32_t least = r.u32();
    return {least, r.u32()};
}
void WorkerClient::pageInput(const PageInput& input) {
    if (!alive()) return;
    Writer w;
    bool panel = false;
    if (input.kind == PageInput::Size) { std::lock_guard l(filmMutex_); panel = panelShown_; }
    if (panel) {
        PageInput with = input;
        with.text = newPanelFile(uint32_t(std::max(input.x, 1)), uint32_t(std::max(input.y, 1)));
        { std::lock_guard l(filmMutex_); with.code = int32_t(panelFile_); }
        put(w, with);
    } else put(w, input);
    if (const std::string problem = write(Msg::PageInput, 0, w.data); !problem.empty()) fail(problem);
}
bool WorkerClient::applyPages() { return Reader(call(Msg::ApplyPages, {}, Msg::SettingsClosed, kNoTimeout)).u32() != 0; }
void WorkerClient::resetPage() { call(Msg::ResetPage, {}, Msg::Ok, kNoTimeout); }

std::vector<Described> WorkerClient::listDescribed(const std::string& component) {
    Writer w;
    w.str(path(component));
    const Bytes b = call(Msg::ListDescribed, w.data, Msg::DescribedList, opt_.callTimeout);
    Reader r(b);
    std::vector<Described> out(r.count(16));
    for (auto& d : out) get(r, d);
    r.end();
    return out;
}
uint32_t WorkerClient::openDescribed(const std::string& component, const std::string& id) {
    Writer w;
    w.str(path(component)); w.str(id);
    return Reader(call(Msg::OpenDescribed, w.data, Msg::ViewOpened, kNoTimeout)).u32(); // it may be busy with something else
}
void WorkerClient::send(const ViewInput& input) {
    if (input.kind == ViewInput::Close) { std::lock_guard lock(mutex_); views_.erase(input.view); }
    if (!alive()) return;
    Writer w;
    put(w, input);
    if (w.data.size() > kMaxPayload) throw WorkerError("this is too much at once");
    if (const std::string problem = write(Msg::ViewInput, 0, w.data); !problem.empty()) fail(problem);
}

InputList WorkerClient::listInputs(const std::string& component) {
    Writer w;
    w.str(path(component));
    Bytes b = call(Msg::ListInputs, w.data, Msg::InputList, opt_.callTimeout);
    Reader r(b);
    InputList list;
    list.inputs.resize(r.count(kGuidSize + 4));
    for (auto& i : list.inputs) { i.path = component; i.guid = readGuid(r); i.name = r.str(); }
    list.masks.resize(r.count(4));
    for (auto& m : list.masks) m = r.str();
    r.end();
    return list;
}

OpenedInput WorkerClient::openInput(const std::string& component, const std::string& file, uint32_t subsong, uint32_t flags) {
    Writer w;
    w.str(path(component)); w.str(path(file)); w.u32(subsong); w.u32(flags);
    Bytes b = call(Msg::OpenInput, w.data, Msg::InputOpened, opt_.callTimeout);
    Reader r(b);
    OpenedInput o;
    o.handle = r.u32();
    o.subsongs = r.u32();
    o.canSeek = r.u32() != 0;
    for (double* v : {&o.length, &o.trackGain, &o.albumGain, &o.trackPeak, &o.albumPeak}) *v = r.f64();
    get(r, o.tech);
    get(r, o.tags);
    o.elsewhere = r.str();
    o.headers = r.str();
    r.end();
    return o;
}

std::vector<Chunk> WorkerClient::readInput(uint32_t handle, uint32_t minFrames) {
    Writer w;
    w.u32(handle); w.u32(minFrames);
    return parseAudio(call(Msg::ReadInput, w.data, Msg::Audio, opt_.callTimeout)).chunks;
}

void WorkerClient::seekInput(uint32_t handle, double seconds) {
    Writer w;
    w.u32(handle); w.f64(seconds);
    call(Msg::SeekInput, w.data, Msg::Ok, opt_.callTimeout);
}

void WorkerClient::closeInput(uint32_t handle) {
    Writer w;
    w.u32(handle);
    call(Msg::CloseInput, w.data, Msg::Ok, opt_.callTimeout);
}

} // namespace lv::bridge
