#include "bridge/chain_host.h"
#include "bridge/loaded_files.h"
#include "check.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace lv::bridge;
using namespace std::chrono_literals;

static std::string g_worker;

static WorkerOptions options(const char* mode) {
    WorkerOptions o;
    o.command = {g_worker, mode};
    o.winePrefix = "/tmp/unused"; // keeps the tests out of the user's data directory
    o.startTimeout = 3000ms;
    o.callTimeout = 1000ms;
    return o;
}
static std::vector<Chunk> block(uint32_t rate = 48000, uint32_t channels = 2, size_t frames = 512) {
    Chunk c{rate, channels, 3, {}};
    for (size_t i = 0; i < frames * channels; ++i) c.samples.push_back(double(int32_t(i * 2654435761u)) / 2147483648.0);
    return {c};
}

static void codec() {
    Writer w;
    w.str("héllo"); w.blob({1, 2, 3}); w.chunks(block());
    Reader r(w.data);
    CHECK(r.str() == "héllo"); CHECK((r.blob() == Bytes{1, 2, 3}));
    CHECK(r.chunks()[0].samples == block()[0].samples); // 32-bit integers survive exactly
    r.end();
    // Every possible truncation is rejected, never read past the end.
    for (size_t n = 0; n < w.data.size(); ++n) {
        Bytes cut(w.data.begin(), w.data.begin() + long(n));
        CHECK_THROWS([&] { Reader t(cut); t.str(); t.blob(); t.chunks(); }(), ProtocolError);
    }
    Writer huge; huge.u32(0xFFFFFFFF);
    CHECK_THROWS([&] { Reader t(huge.data); t.str(); }(), ProtocolError);
    CHECK_THROWS([&] { Reader t(huge.data); t.chunks(); }(), ProtocolError);
    // frames * channels must not wrap.
    Writer wrap; wrap.u32(1); wrap.u32(48000); wrap.u32(32); wrap.u32(0); wrap.u32(0x08000001); wrap.f64(0);
    CHECK_THROWS([&] { Reader t(wrap.data); t.chunks(); }(), ProtocolError);

    // Entries of a playlist are read the same, however they were put in
    PlayerState state;
    state.lists.resize(2);
    state.lists[0].addresses = {{1, {}}};
    state.lists[0].addresses[0].second.path = "there://one";
    state.lists[0].add(3, "there://two", 4);
    state.lists[0].add(7, "", 0);
    state.lists[1].name = "After it";
    state.lists[1].more = state.entries = true;
    state.number = 9;
    state.position = 5;
    state.chooses = true;
    state.chosen = {{6, {}}};
    state.chosen[0].second.path = "there://three";
    state.library = {"/music", "there://"};
    Writer told;
    put(told, state);
    Reader told_(told.data);
    PlayerState back;
    get(told_, back);
    told_.end();
    const auto& got = back.lists[0].addresses;
    CHECK(got.size() == 3 && got[0].first == 1 && got[0].second.path == "there://one" && got[1].first == 3 && got[1].second.path == "there://two" && got[1].second.subsong == 4);
    CHECK(back.entries && back.number == 9 && back.lists[1].more && !back.lists[0].more);
    CHECK(got[2].first == 7 && got[2].second.path.empty() && back.lists[1].name == "After it" && back.lists[1].addresses.empty() && back.position == 5);
    CHECK(back.chooses && back.chosen.size() == 1 && back.chosen[0].first == 6 && back.chosen[0].second.path == "there://three" && back.library == state.library);
    // A picture never says that it is where the page is not
    const auto fits = [](PagePicture p) {
        Writer out;
        put(out, p);
        Reader t(out.data);
        try { get(t, p); return true; } catch (const ProtocolError&) { return false; }
    };
    CHECK(fits({0, 10, 10, 8, 9, 2, 1, Bytes(8)}));
    CHECK(!fits({0, 10, 10, 9, 9, 2, 1, Bytes(8)}));
    CHECK(!fits({0, 10, 10, 0, 10, 2, 1, Bytes(8)}));
    CHECK(!fits({0, 10, 10, 0xFFFFFFFF, 0, 2, 1, Bytes(8)}));
    CHECK(!fits({0, 10, 10, 0, 0, 2, 1, Bytes(7)}));
    CHECK(!fits({0, kMaxPage + 1, 10, 0, 0, 2, 1, Bytes(8)}));
    // Menus have an end
    for (const int deep : {3, 100}) {
        std::vector<MenuEntry> menu{{"x", 0, {}}};
        for (int i = 0; i < deep; ++i) menu = {{"more", 0, menu}, {"", MenuEntry::Separator, {}}};
        Writer out;
        put(out, menu);
        std::vector<MenuEntry> back;
        const auto read = [&] { Reader t(out.data); get(t, back); t.end(); };
        if (deep > 10) CHECK_THROWS(read(), ProtocolError);
        else { read(); CHECK(back.size() == 2 && back[0].entries[0].entries[0].entries[0].text == "x" && back[1].flags == MenuEntry::Separator); }
    }
}

static void roundTrip() {
    WorkerClient c(options("gain"));
    CHECK(c.ident() == "fake-worker"); CHECK(c.pointerBits() == 64);
    auto dsps = c.listDsps("a.dll");
    CHECK(dsps.size() == 1); CHECK(dsps[0].name == "Fake a.dll"); CHECK(dsps[0].guid == "07070707070707070707070707070707");
    c.setChain({{"a.dll", dsps[0].defaultPreset}});
    c.setPreset(0, Bytes(17, 9)); CHECK(c.preset(0) == Bytes(17, 9));
    auto in = block();
    auto out = c.process(in);
    CHECK(out.latency == 0.125); CHECK(out.chunks[0].channelMask == 3);
    for (size_t i = 0; i < in[0].samples.size(); ++i) CHECK(out.chunks[0].samples[i] == in[0].samples[i] * 0.5);
    CHECK_THROWS(c.openInput("x", "missing"), WorkerError);
    c.reset();
    // Larger than a pipe buffer in both directions.
    CHECK(c.process(block(192000, 8, 100000)).chunks[0].frames() == 100000);
}

static void panels() {
    std::mutex m;
    std::condition_variable cv;
    std::vector<PagePicture> pictures;
    std::vector<PageMenu> menus;
    Bytes kept;
    PageCallbacks calls;
    calls.picture = [&](PagePicture p) { std::lock_guard l(m); pictures.push_back(std::move(p)); cv.notify_all(); };
    calls.menu = [&](PageMenu p) { std::lock_guard l(m); menus.push_back(std::move(p)); cv.notify_all(); };
    calls.changed = [&](Bytes b) { std::lock_guard l(m); kept = std::move(b); cv.notify_all(); };
    WorkerClient c(options("gain"), {}, {}, calls);
    const auto wait = [&](auto done) { std::unique_lock l(m); return cv.wait_for(l, 3s, done); };
    CHECK(c.listVisuals("plain.dll").empty());
    const auto all = c.listVisuals("foo_fake.dll");
    CHECK(all.size() == 3 && all[0].name == "Fake visualisation" && all[0].panel && all[0].visual && !all[1].panel && all[2].panel && !all[2].visual);
    CHECK_THROWS(c.showPanel("foo_fake.dll", all[1].id, {}, 100, 60), WorkerError);
    CHECK(c.showPanel("foo_fake.dll", all[0].id, {}, 100, 60) == std::pair(50u, 30u));
    CHECK(wait([&] { return pictures.size() == 1 && pictures[0].width == 100; }));
    // They come through memory that both have, each beside the one before
    const auto colour = [](const PagePicture& p, uint32_t y, uint32_t x) { uint32_t v; std::memcpy(&v, p.row(y) + 4 * x, 4); return v & 0xFFFFFF; };
    { std::lock_guard l(m); CHECK(pictures[0].there && pictures[0].pixels.empty() && pictures[0].place == 1 && colour(pictures[0], 59, 99) == 0x00FF00); }
    // One more picture each time that one was drawn
    const auto sound = [&](double now) { c.sound({now, true, now, block()}); };
    sound(0); sound(0.1);
    PageInput i;
    i.kind = PageInput::Drawn;
    c.pageInput(i);
    sound(0.2); sound(0.3);
    c.reset(); // everything before it was read
    CHECK(wait([&] { return pictures.size() == 2 && pictures[1].w == 5; }));
    { std::lock_guard l(m); CHECK(pictures[1].place == 2 && (colour(pictures[1], 0, 0) & 0xFF0000) && colour(pictures[1], 5, 5) == 0x00FF00 && colour(pictures[0], 0, 0) == 0x00FF00); }
    i.kind = PageInput::Press; i.code = PageInput::Right; i.x = 7;
    c.pageInput(i);
    CHECK(wait([&] { return menus.size() == 1; }) && menus[0].x == 7 && menus[0].entries.size() == 4 && menus[0].entries[2].entries[1].text == "Blue");
    i.kind = PageInput::Choose; i.code = 4;
    c.pageInput(i);
    CHECK(wait([&] { return kept == Bytes{4}; }));
    std::thread window([&] { c.openVisual("foo_fake.dll", all[1].id); });
    while (true) { try { c.closeWindow(); break; } catch (const WorkerError&) { std::this_thread::sleep_for(1ms); } }
    window.join();
}

static void switching() {
    setenv("LUVAR_FAKE_SWITCH", "1", 1);
    std::atomic<int> switched{-1};
    ChainHost h(options("gain"), {{"a.dll", Bytes(20, 5)}}, [&](uint32_t stage, bool off) { if (!stage) switched = off; });
    const auto in = block();
    CHECK(h.process(in).chunks[0].samples[1] == in[0].samples[1] * 0.5);
    std::thread dialog([&] { h.configure(0); });
    while (switched < 0) std::this_thread::sleep_for(1ms);
    CHECK(switched == 1 && h.stages()[0].off);
    CHECK(h.process(in).chunks[0].samples == in[0].samples);
    h.process(in);
    dialog.join();
    unsetenv("LUVAR_FAKE_SWITCH");
}

static void formatChange() {
    WorkerClient c(options("halve-rate"));
    auto out = c.process(block(96000));
    CHECK(out.chunks[0].rate == 48000); CHECK(out.chunks[0].frames() == 256);
}

static void audioDuringDialog() {
    std::atomic<int> events{0};
    WorkerClient c(options("gain"), [&](uint32_t, const Bytes& p) { if (p == Bytes(20, 42)) ++events; });
    std::atomic<bool> closed{false};
    std::thread dialog([&] { CHECK(c.configure(0) == Bytes(20, 42)); closed = true; });
    while (!events) std::this_thread::sleep_for(1ms);
    CHECK(!closed);
    c.process(block()); c.process(block());
    dialog.join();
    CHECK(closed);
}

static void failures() {
    CHECK_THROWS(WorkerClient(options("exit")), WorkerGone);
    CHECK_THROWS(WorkerClient(options("old-version")), WorkerGone);
    { WorkerOptions o; o.command = {"/nonexistent/worker"}; o.winePrefix = "/tmp/unused"; CHECK_THROWS(WorkerClient(o), WorkerGone); }
    { auto o = options("hang-start"); o.startTimeout = 200ms; CHECK_THROWS(WorkerClient(o), WorkerGone); }
    for (const char* mode : {"garbage", "oversized"}) {
        WorkerClient c(options(mode));
        CHECK_THROWS(c.process(block()), WorkerGone); CHECK(!c.alive());
        CHECK_THROWS(c.reset(), WorkerGone);
    }
    { WorkerClient c(options("truncated")); CHECK_THROWS(c.process(block()), ProtocolError); }
    { WorkerClient c(options("refuse")); CHECK_THROWS(c.process(block()), WorkerError); CHECK(c.alive()); c.reset(); }
    for (const char* mode : {"crash", "hang"}) {
        WorkerClient c(options(mode));
        c.process(block()); c.process(block());
        CHECK_THROWS(c.process(block()), WorkerGone); CHECK(!c.alive());
    }
}

static bool waitRunning(ChainHost& h) {
    for (int i = 0; i < 300 && h.state() == ChainHost::State::Restarting; ++i) std::this_thread::sleep_for(10ms);
    return h.state() == ChainHost::State::Running;
}

static void recovery() {
    ChainHost h(options("gain"), {{"a.dll", Bytes(20, 5)}});
    auto in = block();
    CHECK(h.process(in).chunks[0].samples[1] == in[0].samples[1] * 0.5);
    for (int i = 0; i < 3; ++i) {
        ::kill(h.pid(), SIGKILL);
        auto out = h.process(in); // may race with the kill, so allow one processed block
        if (h.state() == ChainHost::State::Running) out = h.process(in);
        CHECK(out.chunks[0].samples == in[0].samples); // bypassed, not lost
        CHECK(waitRunning(h));
        CHECK(h.process(in).chunks[0].samples[1] == in[0].samples[1] * 0.5);
    }
    ::kill(h.pid(), SIGKILL);
    std::this_thread::sleep_for(50ms);
    h.process(in);
    CHECK(h.state() == ChainHost::State::GaveUp); // no endless restart loop
    CHECK(h.process(in).chunks[0].samples == in[0].samples);
    ChainHost odd(options("truncated"), {{"a.dll", Bytes(20, 5)}}); // whose answers cannot be read
    CHECK(odd.process(in).chunks[0].samples == in[0].samples);
}

static void otherChain() { // for the same worker
    const std::vector<Stage> on{{"a.dll", Bytes(20, 5)}}, off{{"a.dll", Bytes(20, 5), true}};
    const auto in = block();
    ChainHost h(options("gain"), on);
    const pid_t pid = h.pid();
    CHECK(h.use(on, {}) && h.use(off, {}) && h.stages()[0].off && h.process(in).chunks[0].samples == in[0].samples);
    CHECK(h.use(on, {}) && h.process(in).chunks[0].samples[1] == in[0].samples[1] * 0.5 && h.pid() == pid);
    // While a window is open, nothing may change under it. It keeps what was changed there
    std::thread dialog([&] { CHECK(h.configure(0) == Bytes(20, 42)); });
    while (!h.open() || h.stages()[0].preset != Bytes(20, 42)) std::this_thread::sleep_for(1ms);
    CHECK(h.use(on, {}) && h.stages()[0].preset == Bytes(20, 42) && !h.use(off, {}) && h.pid() == pid);
    h.process(in);
    h.process(in);
    dialog.join();
    CHECK(!h.open() && h.use(off, {}) && h.pid() == pid);
    // One that died is there again first; one that was ended stays so, and its window closes
    ::kill(pid, SIGKILL);
    for (int i = 0; i < 1000 && h.state() == ChainHost::State::Running; ++i) h.process(in);
    CHECK(h.use(on, {}) && h.pid() != pid && h.process(in).chunks[0].samples[1] == in[0].samples[1] * 0.5);
    std::thread stuck([&] { CHECK_THROWS(h.configure(0), WorkerGone); });
    while (!h.open()) std::this_thread::sleep_for(1ms);
    h.end();
    stuck.join();
    CHECK(h.pid() == -1 && !h.use(on, {}) && h.process(in).chunks[0].samples == in[0].samples);
}

static void loadedFiles() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("luvar-loaded-" + std::to_string(getpid())), users = root / "drive_c/users/x y";
    fs::create_directories(users);
    fs::create_directories(root / "drive_c/windows");
    const std::vector<fs::path> files{users / "Engine.DLL", users / "idle.dll", users / "data.bin", root / "drive_c/windows/w.dll"};
    for (auto& f : files) std::ofstream(f) << "content of " << f.filename().string();
    const auto inode = [](const fs::path& f) { struct stat s{}; CHECK(::stat(f.c_str(), &s) == 0); return s.st_ino; };
    const auto text = [](const fs::path& f) { std::ifstream i(f); return std::string(std::istreambuf_iterator<char>(i), {}); };
    std::vector<ino_t> before;
    for (auto& f : files) before.push_back(inode(f));
    const auto age = fs::last_write_time(files[0]);
    int ready[2];
    CHECK(::pipe(ready) == 0);
    const pid_t other = ::fork(); // has all but the second one loaded
    if (!other) {
        ::setpgid(0, 0);
        bool fine = true;
        for (size_t i : {0, 2, 3}) {
            const int fd = ::open(files[i].c_str(), O_RDONLY);
            fine = fine && ::mmap(nullptr, 5, PROT_READ, MAP_PRIVATE, fd, 0) != MAP_FAILED;
            ::close(fd);
        }
        fine = ::write(ready[1], fine ? "y" : "n", 1) == 1 && fine;
        for (;;) ::pause();
    }
    char c = 0;
    CHECK(::read(ready[0], &c, 1) == 1 && c == 'y');
    const auto run = [&](pid_t own, const char* name) { return freeLoadedFiles(root.string(), own, name); };
    CHECK(run(other, "bridge-test") == 0 && run(-1, "no such worker") == 0 && inode(files[0]) == before[0]); // its own, and those of others
    CHECK(run(-1, "bridge-test") == 1);
    CHECK(inode(files[0]) != before[0] && text(files[0]) == "content of Engine.DLL" && fs::last_write_time(files[0]) == age);
    for (size_t i : {1, 2, 3}) CHECK(inode(files[i]) == before[i]);
    CHECK(run(-1, "bridge-test") == 0); // nobody has the new one
    CHECK(std::distance(fs::directory_iterator(users), fs::directory_iterator()) == 3); // nothing left over
    CHECK(freeLoadedFiles((root / "none").string(), -1) == 0);
    ::kill(other, SIGKILL);
    ::waitpid(other, nullptr, 0);
    fs::remove_all(root);
}

static void decoding() {
    WorkerClient c(options("gain"));
    auto list = c.listInputs("x.dll");
    CHECK(list.inputs.size() == 1 && list.inputs[0].name == "Fake x.dll" && list.inputs[0].guid.size() == 32);
    CHECK(list.masks == std::vector<std::string>{"*.FAKE"});
    CHECK_THROWS(c.openInput("x.dll", "missing"), WorkerError);
    auto o = c.openInput("x.dll", "file", 2);
    CHECK(o.handle == 7 && o.subsongs == 3 && o.canSeek && o.length == 2.5);
    CHECK(o.trackGain == -6.5 && std::isnan(o.albumGain) && o.trackPeak == 0.5 && std::isnan(o.albumPeak));
    CHECK(o.tech.size() == 1 && o.tech[0].second == "Fake");
    CHECK(o.tags.size() == 2 && o.tags[1].first == "artist" && o.tags[1].second == "B2");
    auto count = [&] { int n = 0; while (!c.readInput(o.handle, 64).empty()) ++n; return n; };
    CHECK(c.readInput(o.handle, 64)[0].samples.size() == 64);
    CHECK(count() == 1);
    c.seekInput(o.handle, 0);
    CHECK(count() == 2);
    c.closeInput(o.handle);
    CHECK_THROWS(c.readInput(99, 1), WorkerError);
}

static void winePrefix() {
    char dir[] = "/tmp/luvar-prefix-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string root = dir, seen = root + "/seen";
    // The user's own Wine settings must not reach the worker.
    setenv("WINEPREFIX", "/home/someone/.wine", 1);
    setenv("WINEARCH", "win32", 1);
    setenv("XDG_DATA_HOME", (root + "/data").c_str(), 1);
    auto worker = [&](const std::string& expected, const std::string& locale) {
        WorkerOptions o;
        o.command = {"sh", "-c", "echo \"$WINEPREFIX|$WINEARCH|$LC_ALL\" > " + seen};
        CHECK_THROWS(WorkerClient(o), WorkerGone); // the script is not a worker
        std::string line;
        std::getline(std::ifstream(seen) >> std::ws, line);
        CHECK(line == expected + "||" + locale);
        CHECK(std::filesystem::is_directory(std::filesystem::path(expected).parent_path()));
    };
    unsetenv("LUVAR_WINEPREFIX");
    // Wine needs a UTF-8 locale to open files with non-ASCII names.
    setenv("LC_ALL", "C", 1);
    worker(root + "/data/" APP_NAME "/wine", "C.UTF-8");
    setenv("LC_ALL", "en_US.UTF-8", 1);
    setenv("LUVAR_WINEPREFIX", (root + "/a/b").c_str(), 1);
    worker(root + "/a/b", "en_US.UTF-8");
    std::filesystem::remove_all(root);
}

static std::string read(const std::string& file) {
    std::ifstream in(file);
    return {std::istreambuf_iterator<char>(in), {}};
}

// Windows that a component describes, and what becomes of them if the worker ends
static void described() {
    char dir[] = "/tmp/luvar-described-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string log = std::string(dir) + "/log";
    setenv("LUVAR_FAKE_PAGE", log.c_str(), 1);
#ifdef __SANITIZE_ADDRESS__
    const std::string many = "5000"; // it takes most of a minute for the others
#else
    const std::string many = "200000";
#endif
    setenv("LUVAR_FAKE_ROWS", many.c_str(), 1);
    std::mutex mutex;
    std::condition_variable came;
    std::vector<ViewEvent> events;
    const auto keep = [&](ViewEvent e) { { std::lock_guard l(mutex); events.push_back(std::move(e)); } came.notify_all(); };
    const auto next = [&](uint32_t view, uint32_t kind) { // the first of these, which goes
        std::unique_lock l(mutex);
        std::vector<ViewEvent>::iterator at;
        CHECK(came.wait_for(l, 20s, [&] { return (at = std::find_if(events.begin(), events.end(), [&](auto& e) { return e.view == view && e.kind == kind; })) != events.end(); }));
        ViewEvent e = std::move(*at);
        events.erase(at);
        return e;
    };
    const auto input = [](uint32_t view, uint32_t kind, const std::string& id = "", const std::string& text = "", uint32_t number = 0) {
        ViewInput i;
        i.view = view; i.kind = kind; i.id = id; i.text = text; i.number = number;
        return i;
    };
    {
        WorkerClient c(options("gain"), {}, {}, {}, {}, {}, keep);
        CHECK(c.listDescribed("/x/foo_other.dll").empty());
        const auto all = c.listDescribed("/x/foo_described.dll");
        CHECK(all.size() == 4 && all[0].kind == Described::Page && all[0].place.size() == 2 && all[1].kind == Described::Tree && all[3].name == "Fake biography");
        CHECK_THROWS(c.openDescribed("/x/foo_described.dll", "nothing"), WorkerError);
        const uint32_t page = c.openDescribed("/x/foo_described.dll", "a1"), tree = c.openDescribed("Z:\\x\\foo_described.dll", "a2");
        CHECK(page != tree && next(page, ViewEvent::Controls).controls.size() == 18);
        c.send(input(page, ViewInput::Changed, "server", "there"));
        const auto now = next(page, ViewEvent::Controls);
        CHECK(now.changes && now.controls[1].value == "there" && now.controls[14].checked.size() == 3);
        c.send(input(page, ViewInput::Apply, "", "", 7));
        CHECK(next(page, ViewEvent::Applied).number == 7);
        c.send(input(tree, ViewInput::Rows, "many", "", 8));
        const auto rows = next(tree, ViewEvent::Rows);
        CHECK(rows.number == 8 && rows.rows.size() == std::stoul(many) && rows.rows.back().text == "Track " + std::to_string(rows.rows.size() - 1));
        c.send(input(page, ViewInput::Pressed, "dialog"));
        next(page, ViewEvent::Controls); // that of Apply
        next(page, ViewEvent::Controls);
        std::unique_lock l(mutex);
        CHECK(events.size() == 2 && events[0].kind == ViewEvent::Dialog && events[0].view > kWorkerKeys && events[0].title == "New playlist" && events[1].view == events[0].view);
        events.clear();
        l.unlock();
        c.send(input(page, ViewInput::Close));
        // It ends: what is still open is closed, and says why
        ViewInput much = input(tree, ViewInput::Selected);
        much.ids.assign(1, std::string(kMaxPayload, 'x'));
        CHECK_THROWS(c.send(much), WorkerError);
        CHECK(c.alive());
        ::kill(c.pid(), SIGKILL);
        CHECK(!next(tree, ViewEvent::Closed).problem.empty());
        l.lock();
        CHECK(came.wait_for(l, 5s, [&] { return !events.empty(); }));
        CHECK(events.size() == 1 && events[0].kind == ViewEvent::Closed && events[0].view > kWorkerKeys); // of the page that was closed nothing comes
        events.clear();
        l.unlock();
        c.send(input(tree, ViewInput::Close)); // no harm
    }
    CHECK(read(log).find("opena1:Z:\\x\\foo_described.dll ") != std::string::npos && read(log).find("opena2:Z:\\x\\foo_described.dll ") != std::string::npos);
    uint32_t left = 0;
    { WorkerClient c(options("gain"), {}, {}, {}, {}, {}, keep); left = c.openDescribed("a", "a3"); next(left, ViewEvent::Lines); }
    CHECK(next(left, ViewEvent::Closed).problem.empty()); // by us, so nothing went wrong
    std::filesystem::remove_all(dir);
}

// A program for Linux: paths stay as they are, and nothing is made for Wine
static void native() {
    char dir[] = "/tmp/luvar-native-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string root = dir, log = root + "/log", heard = root + "/heard";
    setenv("LUVAR_FAKE_PAGE", log.c_str(), 1);
    setenv("LUVAR_FAKE_LOG", heard.c_str(), 1);
    for (const bool native : {true, false}) {
        WorkerOptions o = options("gain");
        o.native = native;
        o.winePrefix = root + "/deep/prefix";
        std::filesystem::remove(log); std::filesystem::remove(heard);
        WorkerClient c(o);
        CHECK(std::filesystem::exists(root + "/deep") == !native);
        const auto told = [&](const std::string& unix) { return native ? unix : toWinePath(unix); };
        const auto dsps = c.listDsps("/a/foo_x.so");
        CHECK(dsps[0].name == "Fake " + told("/a/foo_x.so") && dsps[0].path == "/a/foo_x.so");
        CHECK(c.listInputs("/a/foo_x.so").inputs[0].name == "Fake " + told("/a/foo_x.so"));
        CHECK(c.plays("/a/foo_x.so", "fake://song"));
        CHECK(c.openInput("/a/foo_x.so", "fake://song").subsongs == 1);
        c.listen("/a/foo_x.so");
        PlayerState s;
        s.on = true;
        s.started = 1;
        s.track.path = "/music/é.flac";
        s.chooses = true;
        s.chosen = {{0, {}}, {1, {}}};
        s.chosen[0].second.path = "/music/one.flac";
        s.chosen[1].second.path = "fake://two";
        c.setPlayer(s);
        c.reset(); // it has read that
        CHECK(read(heard).rfind(told("/music/é.flac") + "|", 0) == 0);
        CHECK(read(log).find("selected:0one.flac?,1two?,") != std::string::npos);
        CHECK(s.track.path == "/music/é.flac");
    }
    WorkerOptions o;
    o.native = true;
    unsetenv("LUVAR_WINEPREFIX");
    unsetenv("WINEPREFIX");
    setenv("LC_ALL", "C", 1);
    o.command = {"sh", "-c", "echo \"$WINEPREFIX|$WINEDEBUG|$LC_ALL|$LUVAR_COMPONENT_SETTINGS\" > " + root + "/seen"};
    o.settingsFolder = root + "/settings";
    CHECK_THROWS(WorkerClient(o), WorkerGone);
    CHECK(read(root + "/seen") == "||C|" + root + "/settings\n");
    std::filesystem::remove_all(root);
}

int main(int argc, char** argv) {
    CHECK(argc == 3);
    g_worker = argv[1];
    std::string t = argv[2];
    if (t == "codec") codec();
    else if (t == "round_trip") roundTrip();
    else if (t == "panels") panels();
    else if (t == "switching") switching();
    else if (t == "format_change") formatChange();
    else if (t == "audio_during_dialog") audioDuringDialog();
    else if (t == "failures") failures();
    else if (t == "recovery") recovery();
    else if (t == "other_chain") otherChain();
    else if (t == "loaded_files") loadedFiles();
    else if (t == "decoding") decoding();
    else if (t == "wine_prefix") winePrefix();
    else if (t == "described") described();
    else if (t == "native") native();
    else return 2;
}
