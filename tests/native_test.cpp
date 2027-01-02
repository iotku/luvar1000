// Runs luvar-host with a real component compiled for Linux: what tests/wine_test.cpp does with the worker under Wine, except
// for windows, which are described here.
// usage: native-test LUVAR_HOST COMPONENT TEST
#include "bridge/chain_host.h"
#include "check.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <sys/wait.h>
#include <unistd.h>

using namespace lv::bridge;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

enum { Gain, HalfRate, Hold, Throws, Crashes, PresetGain };

static std::vector<Chunk> noise(uint32_t rate, uint32_t channels, size_t frames, uint32_t seed = 1) {
    Chunk c{rate, channels, channels == 1 ? 4u : (1u << channels) - 1, {}};
    for (size_t i = 0; i < frames * channels; ++i) {
        seed = seed * 1664525u + 1013904223u;
        c.samples.push_back(double(int32_t(seed & 0xFFFFFF00u)) / 2147483648.0); // 24-bit, exact in f32 too
    }
    return {c};
}

// The fixture's format: 24-bit samples, so 32-bit components hold them exactly too.
static std::vector<double> writeTestFile(const std::string& path, uint32_t frames, uint32_t subsongs, size_t cut = 0) {
    Writer w;
    w.raw("LVT1", 4);
    for (uint32_t v : {48000u, 2u, frames, subsongs}) w.u32(v);
    auto samples = noise(48000, 2, size_t(frames) * subsongs, 9)[0].samples;
    for (double v : samples) w.u32(uint32_t(int32_t(v * 2147483648.0)));
    w.data.resize(w.data.size() - cut);
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(w.data.data()), std::streamsize(w.data.size()));
    CHECK(f.good());
    return samples;
}

static std::vector<DspInfo> g_dsps;
static Stage stage(int which) {
    static const char* names[] = {"Gain", "Half Rate", "Hold", "Throws", "Crashes", "Preset Gain"};
    for (auto& d : g_dsps) if (d.name == std::string("Fixture: ") + names[which]) return Stage{d.path, d.defaultPreset};
    CHECK(false);
    return {};
}

// luvar-host with nothing in between, for messages that WorkerClient does not know. What it says goes to a file
class Raw {
    int in_ = -1, out_ = -1;
    pid_t pid_ = -1;
    std::thread reader_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::map<uint32_t, std::pair<Msg, Bytes>> replies_;
    uint32_t next_ = 0;
    bool over_ = false;

    bool all(void* to, size_t size) { for (auto p = static_cast<char*>(to); size;) { const ssize_t n = ::read(out_, p, size); if (n <= 0) return false; p += n; size -= size_t(n); } return true; }

public:
    std::string log;
    std::vector<ViewEvent> views; // and what else comes unasked. Locked by wait()
    std::vector<PlayerCommand> commands;
    std::vector<std::pair<uint32_t, Bytes>> presets;

    explicit Raw(const WorkerOptions& opt) {
        char name[] = "/tmp/luvar-native-XXXXXX";
        const int file = mkstemp(name);
        CHECK(file >= 0);
        log = name;
        int a[2], b[2];
        CHECK(!pipe2(a, O_CLOEXEC) && !pipe2(b, O_CLOEXEC));
        pid_ = fork();
        if (!pid_) {
            dup2(a[0], 0); dup2(b[1], 1); dup2(file, 2);
            if (!opt.settingsFolder.empty()) setenv("LUVAR_COMPONENT_SETTINGS", opt.settingsFolder.c_str(), 1);
            execl(opt.command[0].c_str(), opt.command[0].c_str(), nullptr);
            _exit(127);
        }
        ::close(a[0]); ::close(b[1]); ::close(file);
        in_ = a[1]; out_ = b[0];
        reader_ = std::thread([this] {
            for (Header h; all(&h, sizeof h);) {
                checkHeader(h);
                Bytes payload(h.size);
                if (!all(payload.data(), payload.size())) break;
                std::lock_guard lock(mutex_);
                Reader r(payload);
                if (h.id) replies_[h.id] = {Msg(h.type), payload};
                else if (Msg(h.type) == Msg::View) { views.emplace_back(); get(r, views.back()); r.end(); }
                else if (Msg(h.type) == Msg::Command) { PlayerCommand c; get(r, c); r.end(); if (c.kind != PlayerCommand::Selection) commands.push_back(std::move(c)); }
                else if (Msg(h.type) == Msg::PresetChanged) { const uint32_t n = r.u32(); presets.emplace_back(n, r.blob()); }
                changed_.notify_all();
            }
            std::lock_guard lock(mutex_);
            over_ = true;
            changed_.notify_all();
        });
    }
    ~Raw() { end(); std::filesystem::remove(log); }
    int end() { // its exit code, or minus the signal
        if (pid_ < 0) return 0;
        ::close(in_);
        int status = 0;
        waitpid(pid_, &status, 0);
        pid_ = -1;
        reader_.join();
        ::close(out_);
        const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
        if (code) std::cerr << "luvar-host ended with " << code << "\n" << said();
        return code;
    }
    bool isOver() const { return over_; } // in wait()
    std::string said() { std::ifstream f(log); return {std::istreambuf_iterator<char>(f), {}}; }
    template <class F> bool wait(F done, std::chrono::milliseconds limit = 15s) { std::unique_lock lock(mutex_); return changed_.wait_for(lock, limit, done); }
    uint32_t post(Msg type, const Bytes& payload, bool answered = true) {
        const Header h = makeHeader(type, answered ? ++next_ : 0, payload.size());
        CHECK(::write(in_, &h, sizeof h) == ssize_t(sizeof h) && ::write(in_, payload.data(), payload.size()) == ssize_t(payload.size()));
        return h.id;
    }
    Bytes reply(uint32_t id, Msg expected) {
        CHECK(wait([&] { return over_ || replies_.count(id); }));
        std::lock_guard lock(mutex_);
        CHECK(replies_.count(id));
        const auto [type, payload] = replies_[id];
        replies_.erase(id);
        if (type == Msg::Error) throw WorkerError(Reader(payload).str());
        CHECK(type == expected);
        return payload;
    }
    bool answered(uint32_t id) { std::lock_guard lock(mutex_); return replies_.count(id) != 0; }
    template <class... T> Bytes call(Msg type, Msg expected, const T&... texts) { Writer w; (w.str(texts), ...); return reply(post(type, w.data), expected); }
    void input(uint32_t view, uint32_t kind, uint32_t number = 0, const std::string& id = "", const std::string& text = "", std::vector<std::string> ids = {}, uint32_t row = 0, uint32_t column = 0) {
        ViewInput i;
        i.view = view; i.kind = kind; i.number = number; i.id = id; i.text = text; i.ids = std::move(ids); i.row = row; i.column = column;
        Writer w;
        put(w, i);
        post(Msg::ViewInput, w.data, false);
    }
    void setPlayer(const PlayerState& s) { Writer w; put(w, s); post(Msg::SetPlayer, w.data, false); }
    std::vector<Described> described(const std::string& so) {
        const Bytes b = call(Msg::ListDescribed, Msg::DescribedList, so);
        Reader r(b);
        std::vector<Described> out(r.count(16));
        for (auto& d : out) get(r, d);
        r.end();
        return out;
    }
    uint32_t open(const std::string& so, const std::string& name) {
        for (auto& d : described(so)) if (d.name == name) return Reader(call(Msg::OpenDescribed, Msg::ViewOpened, so, d.id)).u32();
        CHECK(!"no such window");
        return 0;
    }
    // The next event of that kind, which is taken out
    ViewEvent event(uint32_t kind, uint32_t view = 0, int line = __builtin_LINE()) {
        ViewEvent e;
        const bool came = wait([&] {
            const auto at = std::find_if(views.begin(), views.end(), [&](auto& v) { return v.kind == kind && (!view || v.view == view); });
            if (at == views.end()) return false;
            e = std::move(*at);
            views.erase(at);
            return true;
        });
        if (!came) std::cerr << "nothing of kind " << kind << " came, line " << line << "\n" << said();
        CHECK(came);
        return e;
    }
};
static std::string controlOf(const ViewEvent& e, const std::string& id) { for (auto& c : e.controls) if (c.id == id) return c.value; return "none"; }

static void decoding(WorkerClient& c, const std::string& so) {
    char dir[] = "/tmp/luvar-decode-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string root = dir;
    constexpr uint32_t kFrames = 50000;
    const std::string good = root + "/\u00dcbung \u97f3 #1?.lvt";
    const auto samples = writeTestFile(good, kFrames, 2);

    auto list = c.listInputs(so);
    CHECK(list.inputs.size() == 2 && list.inputs[0].name != list.inputs[1].name);
    CHECK(list.masks == std::vector<std::string>{"*.LVT"});

    auto a = c.openInput(so, good, 0);
    auto b = c.openInput(so, good, 1); // both stay open
    CHECK(a.handle != b.handle && b.subsongs == 2 && b.canSeek && b.length == double(kFrames) / 48000);
    CHECK(std::abs(b.trackGain + 6.5) < 1e-6 && std::isnan(b.albumGain) && std::isnan(b.trackPeak));
    auto has = [](const OpenedInput::Fields& f, const char* name, const char* value) {
        return std::any_of(f.begin(), f.end(), [&](auto& p) { return p.first == name && p.second == value; });
    };
    CHECK(has(b.tech, "samplerate", "48000") && has(b.tags, "title", "\u00dcbung 2"));
    // Services the player provides to decoders, exercised by the fixture.
    CHECK(has(b.tech, "md5", "900150983CD24FB0D6963F7D28E17F72") || has(b.tech, "md5", "900150983cd24fb0d6963f7d28e17f72"));
    CHECK(has(b.tech, "track_note", "kept"));
    CHECK(has(b.tech, "bessel", "1093.588354511") && has(b.tech, "bessel_2.5", "1.515339447"));
    CHECK(has(b.tech, "output_bits", "32") && has(b.tech, "track_handles", "ok"));
    CHECK(has(b.tech, "id3_title", "Test") && has(b.tech, "trailing", "none"));
    CHECK(has(b.tags, "artist", "First") && has(b.tags, "artist", "Second"));

    auto readAll = [&](uint32_t handle) {
        std::vector<double> all;
        for (;;) {
            auto chunks = c.readInput(handle, 4096);
            if (chunks.empty()) return all;
            for (auto& k : chunks) {
                CHECK(k.rate == 48000 && k.channels == 2 && k.channelMask == 3);
                all.insert(all.end(), k.samples.begin(), k.samples.end());
            }
        }
    };
    const auto middle = samples.begin() + kFrames * 2;
    CHECK(readAll(b.handle) == std::vector<double>(middle, samples.end()));
    CHECK(c.readInput(b.handle, 1).empty()); // reading past the end stays harmless
    CHECK(readAll(a.handle) == std::vector<double>(samples.begin(), middle));
    c.seekInput(a.handle, 0);
    CHECK(!c.readInput(a.handle, 1).empty());
    c.seekInput(a.handle, 1000.0 / 48000); // not at the end this time
    CHECK(readAll(a.handle) == std::vector<double>(samples.begin() + 2000, middle));
    c.seekInput(b.handle, 12345.0 / 48000);
    CHECK(readAll(b.handle) == std::vector<double>(middle + 12345 * 2, samples.end()));
    c.closeInput(a.handle);
    CHECK_THROWS(c.readInput(a.handle, 1), WorkerError);
    CHECK_THROWS(c.openInput(so, good, 2), WorkerError);

    CHECK_THROWS(c.openInput(so, root + "/missing.lvt"), WorkerError);
    CHECK_THROWS(c.openInput(so, root + "/other.xyz"), WorkerError);
    std::ofstream(root + "/mini.lvt") << "LVTR";
    try { c.openInput(so, root + "/mini.lvt"); CHECK(!"opened without its shared file"); }
    catch (const WorkerError& e) { CHECK(e.what() == "fixture could not load (file not found: " + root + "/Shared.LVTLIB)"); }
    writeTestFile(root + "/Shared.LVTLIB", 10, 1);
    c.closeInput(c.openInput(so, root + "/mini.lvt").handle);
    writeTestFile(root + "/cut.lvt", kFrames, 1, 1000);
    auto t = c.openInput(so, root + "/cut.lvt");
    CHECK_THROWS(readAll(t.handle), WorkerError);
    CHECK(c.alive());

    // What a component leaves to the player
    CHECK(c.plays(so, "fixture://x") && !c.plays(so, "other://x"));
    const auto web = c.openInput(so, "fixture://web/x");
    CHECK(web.elsewhere == "http://host/stream?id=1" && web.headers == "X-Key: abc\r\n" && web.length == 7 && has(web.tags, "title", "web/x"));
    const std::string unknown = root.substr(1) + "/\u00dcbung.xyz";
    CHECK(c.openInput(so, "fixture://local/" + unknown).elsewhere == "http://host/plain"); // there is no such file
    std::ofstream("/" + unknown) << "something";
    CHECK(c.openInput(so, "fixture://local/" + unknown).elsewhere == "/" + unknown);
    writeTestFile(root + "/plain.lvt", 10, 1); // which a component decodes itself
    const auto decoded = c.openInput(so, "fixture://local/" + root.substr(1) + "/plain.lvt");
    CHECK(decoded.elsewhere.empty() && c.readInput(decoded.handle, 1)[0].frames() == 10);
    std::filesystem::remove_all(root);
}

// A command on tracks: their sound comes from here, and the tags that are changed come back
static void onTracks(const WorkerOptions& opt, const std::string& so) {
    std::mutex mutex;
    std::vector<PlayerCommand> told;
    std::map<uint32_t, int> left; // of what is open, in blocks of 0.1 s
    std::map<uint32_t, Bytes> parts; // of what a server sends
    int asked = 0;
    bool wrong = false;
    WorkerClient* worker = nullptr;
    TagResult answer = TagResult::Written;
    WorkerClient w(opt, {}, [&](PlayerCommand c) {
        std::lock_guard l(mutex);
        if (c.kind == PlayerCommand::Tag) worker->answerTags(c.index, answer);
        told.push_back(std::move(c));
    }, {}, {}, [&](SourceQuestion q) {
        std::lock_guard l(mutex);
        ++asked;
        if (q.kind == SourceQuestion::Close) { left.erase(q.source); parts.erase(q.source); return; }
        SourceAnswer a;
        a.number = q.number;
        if (q.kind == SourceQuestion::Open) {
            wrong |= q.path != "/music/a.flac" && q.path != "/music/broken.flac" && q.path != "http://host/b" && q.path != "server://song/1.mp3";
            if (q.path == "/music/broken.flac") a.problem = "cannot be read";
            else left[q.number] = 30;
            a.canSeek = q.path == "/music/a.flac";
            a.track.known = true;
            a.track.length = 3;
        } else if (q.kind == SourceQuestion::Web) {
            const std::string body = q.method + " " + q.path.substr(11) + " " + q.headers + std::string(q.body.begin(), q.body.end());
            a.status = q.path == "http://web/missing" ? "404 Not Found" : "200 OK";
            a.headers = "Content-Type: text/plain\r\nset-cookie: a=1\r\nSet-Cookie:b\r\n";
            a.body.assign(body.begin(), body.end());
            if (q.path == "http://web/down") { a.status.clear(); a.problem = "nobody there"; }
            wrong |= q.parts != (q.method == "GET");
            if (q.parts && a.problem.empty()) parts[q.number] = std::exchange(a.body, {});
        } else if (q.kind == SourceQuestion::More) { // a few bytes each time
            Bytes& rest = parts.at(q.source);
            const auto end = rest.begin() + long(std::min<size_t>(rest.size(), 5));
            a.body.assign(rest.begin(), end);
            rest.erase(rest.begin(), end);
            if (a.body.empty()) parts.erase(q.source);
        } else if (q.kind == SourceQuestion::Cover) { if (q.source == SourceQuestion::Front && q.path == "/music/a.flac") a.picture = Bytes(77, 1); }
        else if (q.kind == SourceQuestion::Seek) left[q.source] = 30 - int(q.seconds * 10);
        else for (double s = 0; s < q.seconds && left[q.source] > 0; s += 0.1) { --left[q.source]; a.chunks.push_back({44100, 2, 3, std::vector<double>(8820, 0.25)}); }
        worker->answer(a);
    });
    worker = &w;
    auto all = w.listCommands(so);
    std::stable_partition(all.begin(), all.end(), [](auto& c) { return !c.group; }); // the order is that of the component's parts
    CHECK(all.size() == 4 && !all[0].group && !all[1].group && all[2].group && all[3].group && all[2].name == "Choose" && all[0].name == "Measure" && all[0].about == "Measures tracks." && all[0].menu == std::vector<std::string>{"Fixture tools"} && all[0].usual && !all[1].usual);
    std::vector<TrackData> tracks(4);
    tracks[0].path = "/music/a.flac"; tracks[1].path = "/music/broken.flac"; tracks[2].path = "http://host/b"; tracks[3].path = "server://song/1.mp3";
    for (auto& t : tracks) { t.known = true; t.length = 3; t.tags = {{"TITLE", "T"}, {"ARTIST", "First"}, {"COMMENT", "x"}}; }
    for (int again = 0; again < 2; ++again) {
        told.clear();
        const auto t = Clock::now();
        w.runCommand(so, all[0].id, tracks);
        CHECK(Clock::now() - t < 20s);
        std::lock_guard l(mutex);
        CHECK(told.size() == 1 && told[0].kind == PlayerCommand::Tag && told[0].tracks.size() == 4 && !wrong && left.empty() && parts.empty());
        const auto tag = [&](size_t i, const char* name) { std::string out; for (auto& [n, v] : told[0].tracks[i].tags) if (!strcasecmp(n.c_str(), name)) out += v + ";"; return out; };
        CHECK(told[0].tracks[0].path == "/music/a.flac" && told[0].tracks[1].path == "/music/broken.flac" && told[0].tracks[2].path == "http://host/b" && told[0].tracks[3].path == "server://song/1.mp3");
        const std::string page = "GET page X-Key: abc\r\n|", missing = "404 Not Found|";
        CHECK(tag(0, "asked") == page + page + missing + "GET missing |" + missing + "nobody there|POST form Content-Type: application/x-www-form-urlencoded\r\na%20b=1%262&c=~|200 OK|text/plain|6|POST json Content-Type: application/json\r\n{}|;");
        CHECK(tag(0, "measured") == "2.0 of 3.0 at 0.25, 77 bytes, none;" && tag(1, "measured") == "cannot be read;" && tag(2, "measured") == "3.0 of 3.0 at 0.25, none, none;" && tag(3, "measured") == tag(2, "measured"));
        CHECK(tag(0, "artist") == "First;Second;" && tag(0, "title").empty() && tag(0, "comment") == ";" && tag(0, "replaygain_track_gain") == "-6.50 dB;");
    }
    { std::lock_guard l(mutex); CHECK(asked > 10); }
    // The user may refuse, of which the component hears
    const auto refused = [&](const TrackCommand& c, const MenuWay& way) {
        { std::lock_guard l(mutex); told.clear(); answer = TagResult::Refused; }
        w.runCommand(so, c.id, tracks, way);
        std::lock_guard l(mutex);
        answer = TagResult::Written;
        return told.size() == 2 && told[0].kind == PlayerCommand::Tag && told[1].kind == PlayerCommand::Stop;
    };
    CHECK(refused(all[0], {}));
    CHECK_THROWS(w.runCommand(so, all[1].id, tracks), WorkerError);
    CHECK_THROWS(w.runCommand(so, std::string(32, '0'), tracks), WorkerError);

    // Menus that are made for the tracks
    CHECK(w.listEntries(so, all[2].id, tracks).empty()); // not for so many
    tracks.resize(2);
    const auto chosen = [&](const TrackCommand& c, const MenuWay& way) {
        { std::lock_guard l(mutex); told.clear(); }
        w.runCommand(so, c.id, tracks, way);
        std::lock_guard l(mutex);
        CHECK(told.size() == 1 && told[0].tracks.size() == 2 && told[0].tracks[1].tags.size() == 1);
        return told[0].tracks[1].tags[0].second;
    };
    const auto text = [](const auto& self, const std::vector<MenuEntry>& list) -> std::string { std::string s; for (auto& e : list) { s += e.text + std::to_string(e.flags); if (!e.entries.empty()) s += "(" + self(self, e.entries) + ")"; s += ","; } return s; };
    const std::string rest = "16,A & B10,4,Not now1,More0(2 tracks2,),None1,"; // Hidden, Checked | Radio, Separator, Off
    CHECK(text(text, w.listEntries(so, all[2].id, tracks)) == rest);
    CHECK(text(text, w.listEntries(so, all[2].id, tracks)) == "Now and then0," + rest);
    for (int again = 0; again < 2; ++again) CHECK(chosen(all[2], {{1, "A & B"}}) == "A & B" && chosen(all[2], {{4, "More"}, {0, "2 tracks"}}) == "2 tracks"); // also where it is not any more
    CHECK(refused(all[2], {{4, "More"}, {0, "2 tracks"}}));
    for (const MenuWay& way : {MenuWay{}, MenuWay{{0, "Gone"}}, MenuWay{{3, "Not now"}}, MenuWay{{4, "More"}}, MenuWay{{9, "Not seen"}}}) CHECK_THROWS(w.runCommand(so, all[2].id, tracks, way), WorkerError);
    CHECK(text(text, w.listEntries(so, all[3].id, tracks)) == std::string("Careless0,")); // no menu after all
    CHECK(chosen(all[3], {{0, "Careless"}}) == "Careless");
}

// What it has in the menus of the window
static void inMenus(const WorkerOptions& opt, const std::string& so) {
    WorkerClient w(opt);
    auto all = w.listMain(so);
    CHECK(all.size() == 3); // the settings of a DSP and visualisations are elsewhere
    CHECK(all[0].name == "Fixture toggle" && all[0].text == "Turn it on" && all[0].about == "Turns something on and off" && all[0].flags == 0);
    CHECK((all[0].menu == std::vector<std::string>{"Playback", "Fixture tools"}));
    CHECK(all[1].flags == MenuEntry::Hidden && all[2].flags == 0 && all[2].text == "Fixture later");
    CHECK_THROWS(w.runMain(so, all[2].id), WorkerError);
    CHECK_THROWS(w.runMain(so, std::string(32, '0')), WorkerError);
    const auto now = w.runMain(so, all[0].id);
    CHECK(now.size() == 3 && now[0].text == "Turn it off" && now[0].flags == MenuEntry::Checked && now[0].name == all[0].name);
    w.runMain(so, all[1].id);
    CHECK(w.runMain(so, all[0].id) == all);
}

// A component asks what is in the library, and hears of what changes
static void inLibrary(const WorkerOptions& opt, const std::string& so) {
    char dir[] = "/tmp/luvar-library-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string log = std::string(dir) + "/log";
    setenv("LUVAR_FIXTURE_LIBRARY", log.c_str(), 1);
    std::atomic<int> asked = 0, copied = 0;
    WorkerClient w(opt, {}, [&](PlayerCommand c) { asked += c.kind == PlayerCommand::Library; copied += c.kind == PlayerCommand::Copy && c.name == "Räume: 3"; });
    const auto noted = [&](const std::string& what) {
        for (int i = 0; i < 500; ++i, std::this_thread::sleep_for(20ms)) {
            std::ifstream f(log);
            const std::string all{std::istreambuf_iterator<char>(f), {}};
            if (all == what) return true;
        }
        return false;
    };
    const auto track = [](const std::string& path, const std::string& title) { TrackData t; t.path = path; t.known = true; t.length = 3; t.tags = {{"title", title}}; return t; };
    std::string id;
    for (auto& v : w.listVisuals(so)) if (v.name == "Fixture library") id = v.id;
    CHECK(!asked); // nothing of it is there for those that do not care
    std::thread answer([&] { // while the component waits
        for (int i = 0; i < 500 && !asked; ++i) std::this_thread::sleep_for(20ms);
        w.setLibrary({{}, {track("/m/a.flac", "One"), track("web://b", "Two")}, false});
        std::this_thread::sleep_for(200ms);
        w.setLibrary({{}, {track("/m/c.flac", "Three")}, true});
    });
    w.openVisual(so, id);
    answer.join();
    CHECK(asked == 1 && noted("all 3 One Three Two in it\nready\n"));
    w.setLibrary({{trackKey("/m/a.flac", 0), trackKey("/m/unknown.flac", 0)}, {track("/m/c.flac", "Drei")}, false});
    w.setLibrary({{}, {track("/m/d.flac", "Four")}, true});
    CHECK(noted("all 3 One Three Two in it\nready\nremoved 1 One\nadded 1 Four\nmodified 1 Drei\n"));
    w.openVisual(so, id); // it is at hand
    CHECK(asked == 1 && noted("all 3 One Three Two in it\nready\nremoved 1 One\nadded 1 Four\nmodified 1 Drei\nall 3 Drei Four Two in it\n"));
    CHECK(copied == 2);
    // Many
    LibraryPart many;
    for (int i = 0; i < 200000; ++i) {
        many.tracks.push_back(track("/many/" + std::to_string(i), "x"));
        if (many.tracks.size() == 20000) { w.setLibrary(many); many = {}; }
    }
    many.last = true;
    std::filesystem::remove(log);
    const auto begun = Clock::now();
    w.setLibrary(many);
    CHECK(noted("added 200000 x\n"));
    std::cout << "200000 tracks after " << std::chrono::duration<double>(Clock::now() - begun).count() << " s\n";
    unsetenv("LUVAR_FIXTURE_LIBRARY");
    std::filesystem::remove_all(dir);
}

static void switching(const WorkerOptions& opt, const std::string& so, Stage gain, const Stage& hold) {
    std::mutex mutex;
    std::vector<std::pair<uint32_t, bool>> told;
    WorkerClient w(opt, {}, {}, {}, [&](uint32_t stage, bool off) { std::lock_guard lock(mutex); told.emplace_back(stage, off); });
    const std::vector<Chunk> in{{44100, 2, 3, std::vector<double>(2048, 0.5)}};
    const auto level = [&] { w.reset(); return w.process(in, kFlush).chunks.at(0).samples.at(7); };
    w.setChain({gain, hold});
    CHECK(level() == 0.25);
    gain.off = true;
    w.setChain({gain, hold});
    CHECK(level() == 0.5 && w.preset(0) == gain.preset); // its settings stay within reach
    gain.off = false;
    w.setChain({gain, hold});
    std::string id;
    for (auto& v : w.listVisuals(so)) if (v.name == "Fixture switch") id = v.id;
    w.openVisual(so, id);
    CHECK(level() == 0.5);
    w.openVisual(so, id);
    CHECK(level() == 0.25);
    std::lock_guard lock(mutex);
    CHECK((told == std::vector<std::pair<uint32_t, bool>>{{0, true}, {0, false}}));
}

// What a component hears of playback, for reporting it to a server
static void listening(WorkerOptions opt, const std::string& so) {
    char folder[] = "/tmp/luvar-listen-XXXXXX";
    CHECK(mkdtemp(folder));
    opt.settingsFolder = folder;
    std::string expected;
    const auto hears = [&](const std::string& more) {
        expected += more;
        std::string now;
        for (int i = 0; i < 80; ++i) {
            std::ifstream f(std::string(folder) + "/native-profile/heard.txt");
            now.assign(std::istreambuf_iterator<char>(f), {});
            now.erase(std::remove(now.begin(), now.end(), '\r'), now.end());
            if (now.size() >= expected.size()) break;
            std::this_thread::sleep_for(100ms);
        }
        if (now != expected) std::cerr << "heard:\n" << now << "expected:\n" << expected;
        CHECK(now == expected);
    };
    PlayerState s;
    {
        WorkerClient w(opt);
        CHECK(w.listens(so));
        w.listen(so);
        s.on = s.canSeek = true;
        s.started = 1;
        s.position = 3.5;
        s.track = {"/music/a.flac", 0, true, 10, -6, NAN, NAN, NAN, {{"codec", "FLAC"}}, {{"title", "\u00dcbung"}, {"replaygain_track_gain", "-6 dB"}}};
        w.setPlayer(s);
        hears("starting\nnew file:///music/a.flac|\u00dcbung|10\nhalf\n"); // time goes on by itself
        s.position = 5.5;
        s.paused = true;
        w.setPlayer(s);
        hears("pause\n");
        s.paused = false;
        w.setPlayer(s);
        hears("go on\n");
        s.position = 1;
        w.setPlayer(s);
        hears("seek 1\n");
        s.track.tags = {{"title", "Other song"}};
        w.setPlayer(s);
        hears("song Other song\n");
        s.started = 2; // the same once more
        s.position = 0;
        w.setPlayer(s);
        hears("new file:///music/a.flac|Other song|10\n");
        s.on = false;
        w.setPlayer(s);
        hears("stop\n");
        s.on = true;
        s.started = 3;
        s.track.path = "fixture://web/a";
        w.setPlayer(s);
        hears("starting\nnew fixture://web/a|Other song|10\n");
        const auto next = [&](const char* path, std::vector<std::string> library, const std::string& place) {
            ++s.started;
            s.track.path = path;
            s.library = std::move(library);
            w.setPlayer(s);
            hears("new " + std::string(*path == '/' ? "file://" : "") + path + "|Other song|10\n" + (place.empty() ? "" : "in the library: " + place + "\n"));
        };
        next("/music/new/b.flac", {"/other", "/music"}, "new/b.flac");
        next("/music/new/b.flac", {"/music/ne"}, ""); // only the name begins like it
        next("fixture://web/a", {"fixture://web"}, "a");
        s.library.clear();
    }
    hears("stop\n"); // as the worker ended
    {   // Another worker takes over, which is only told of the next track
        WorkerClient w(opt);
        w.listen(so);
        s.reported = true;
        s.position = 4.5;
        w.setPlayer(s);
        std::this_thread::sleep_for(2500ms);
        s.reported = false;
        ++s.started;
        s.position = 0;
        w.setPlayer(s);
        hears("new fixture://web/a|Other song|10\n");
    }
    std::filesystem::remove_all(folder);
}

static void dsps(const WorkerOptions& opt, const std::string& so) {
    const auto pass = [](const char* name) { std::cout << "ok   " << name << std::endl; };
    WorkerClient c(opt);
    CHECK(c.pointerBits() == sizeof(void*) * 8 && g_dsps.size() == 6 && std::count_if(g_dsps.begin(), g_dsps.end(), [](auto& d) { return d.hasConfig && d.name == "Fixture: Preset Gain"; }) == 1);
    CHECK(c.listVersions(so).size() == 1 && c.listVersions(so)[0].name == "Bridge test fixture" && c.listVersions(so)[0].about == "Test DSPs for the component bridge.");
    auto in = noise(44100, 2, 4096);
    c.setChain({stage(Gain)});
    auto out = c.process(in).chunks;
    CHECK(out.size() == 1 && out[0].rate == 44100 && out[0].channelMask == 3 && out[0].samples.size() == in[0].samples.size());
    for (size_t i = 0; i < in[0].samples.size(); ++i) CHECK(out[0].samples[i] == in[0].samples[i] * 0.5);
    pass("gain is bit-exact, stdout noise is harmless");
    c.setChain({});
    auto surround = noise(192000, 6, 1000);
    CHECK(c.process(surround).chunks[0].samples == surround[0].samples);
    c.setChain({stage(HalfRate), stage(Gain)});
    out = c.process(noise(96000, 2, 4096)).chunks;
    CHECK(out.size() == 1 && out[0].rate == 48000 && out[0].frames() == 2048);
    c.setChain({stage(Hold)});
    auto held = c.process(in);
    CHECK(held.chunks.empty() && std::fabs(held.latency - 4096 / 44100.0) < 1e-9);
    out = c.process({}, kEndOfTrack | kFlush).chunks;
    CHECK(out.size() == 1 && out[0].samples == in[0].samples);
    c.process(in);
    c.reset();
    CHECK(c.process({}, kFlush).chunks.empty());
    pass("chains, other rates, tails and reset");

    c.setChain({stage(Throws)});
    try { c.process(in); CHECK(false); } catch (const WorkerError& e) { CHECK(std::string(e.what()) == "fixture failure"); } // with the component's own words
    CHECK(c.alive());
    for (const char* other : {"/nonexistent.so", "relative.so", "/proc/self/exe"}) CHECK_THROWS(c.listDsps(other), WorkerError);
    CHECK_THROWS(c.setChain({{so, Bytes(16, 0)}}), WorkerError);
    CHECK_THROWS(c.preset(5), WorkerError);
    pass("errors leave the host usable");

    {
        ChainHost h(opt, {stage(Gain)});
        CHECK(h.process(in).chunks[0].samples[7] == in[0].samples[7] * 0.5);
        ::kill(h.pid(), SIGKILL);
        const auto t = Clock::now();
        while (h.state() == ChainHost::State::Running && Clock::now() - t < 5s) h.process(in);
        while (h.state() == ChainHost::State::Restarting && Clock::now() - t < 30s) std::this_thread::sleep_for(5ms);
        CHECK(h.state() == ChainHost::State::Running && h.process(in).chunks[0].samples[7] == in[0].samples[7] * 0.5);
        pass("killed host is replaced");
    }
    auto big = noise(192000, 2, 4096);
    c.setChain({stage(Gain), stage(PresetGain), stage(Gain), stage(PresetGain)});
    const auto start = Clock::now();
    for (int i = 0; i < 500; ++i) c.process(big);
    std::cout << "     4 DSPs, 192 kHz stereo: " << 500 * 4096 / 192000.0 / std::chrono::duration<double>(Clock::now() - start).count() << "x real time\n";
}

// A component that crashes ends the host at once, with a word on why
static void crashes(const WorkerOptions& opt, const std::string& so) {
    const auto in = noise(44100, 2, 256);
    for (const bool abort : {false, true}) {
        if (abort) setenv("LUVAR_FIXTURE_ABORT", "1", 1);
        Raw h(opt);
        Writer chain;
        chain.u32(1); chain.str(so); chain.blob(stage(Crashes).preset); chain.u32(0);
        h.reply(h.post(Msg::SetChain, chain.data), Msg::Ok);
        Writer block;
        block.u32(0);
        block.chunks(in);
        const auto t = Clock::now();
        h.post(Msg::Process, block.data);
        CHECK(h.wait([&] { return h.isOver(); }) && Clock::now() - t < 5s);
        const std::string said = h.said();
        std::cout << said;
        CHECK(said.find(abort ? "SIGABRT" : "SIGSEGV") != said.npos && said.find("foo_dsp_fixture.so crashed") != said.npos);
        CHECK(h.end() == (abort ? 71 : 70));
        unsetenv("LUVAR_FIXTURE_ABORT");
        ChainHost chainHost(opt, {stage(Crashes)}); // and the player goes on without it
        for (const auto begun = Clock::now(); chainHost.state() != ChainHost::State::GaveUp && Clock::now() - begun < 60s;) {
            CHECK(chainHost.process(in).chunks[0].samples == in[0].samples);
            std::this_thread::sleep_for(5ms);
        }
        CHECK(chainHost.state() == ChainHost::State::GaveUp);
    }
}

// What a component does in the background is waited for as the host ends, but not for ever
static void ending(const WorkerOptions& opt, const std::string& so) {
    const std::string finished = "/tmp/luvar-finished-" + std::to_string(getpid());
    setenv("LUVAR_FIXTURE_END", finished.c_str(), 1);
    { // One that is only asked for its parts, and for music, is not told that the player has started, as under Wine
        Raw h(opt);
        h.described(so);
        Writer w;
        w.str(so); w.str("fixture://local/nothing"); w.u32(0); w.u32(0);
        try { h.reply(h.post(Msg::OpenInput, w.data), Msg::InputOpened); } catch (const WorkerError&) {}
        CHECK(h.end() == 0 && !std::filesystem::exists(finished));
    }
    for (const bool hangs : {false, true}) {
        if (hangs) setenv("LUVAR_FIXTURE_HANG", "1", 1);
        Raw h(opt);
        h.open(so, "Fixture library"); // the player has started, as it is told
        const auto t = Clock::now();
        CHECK(h.end() == 0 && Clock::now() - t < 4s);
        CHECK(std::filesystem::exists(finished) != hangs);
        std::filesystem::remove(finished);
    }
    unsetenv("LUVAR_FIXTURE_END");
    unsetenv("LUVAR_FIXTURE_HANG");
}

static void folders(const WorkerOptions& opt, const std::string& so) {
    WorkerClient w(opt);
    CHECK(w.listViewers(so).folder == "fixture://" && w.listViewers(so).names.empty() && w.listSettings(so).empty());
    size_t parts = 0;
    const auto list = [&](const char* address) {
        std::vector<TrackData> out;
        return w.listFolder(so, address, [&](TrackData&& t) { out.push_back(std::move(t)); }, [&](size_t) { ++parts; }) ? std::optional(out) : std::nullopt;
    };
    const auto all = list("fixture://box");
    CHECK(all && all->size() == 1500 && parts == 2);
    CHECK(all->front().path == "fixture://box/1.mp3" && all->front().length == 7 && all->back().path == "fixture://box/More/1499.mp3");
    CHECK(all->back().tags == (Fields{{"title", "box/More/1499.mp3"}}));
    CHECK(!list("other://box") && !list("/tmp"));
    CHECK_THROWS(list("fixture://closed"), WorkerError);
}

static void covers(const WorkerOptions& opt, const std::string& so) { // one that takes long holds up neither files nor whoever does not want it any more
    WorkerClient w(opt);
    const auto cover = [&](const char* address, const std::function<bool()>& unwanted = {}) { const Bytes b = w.findArtwork(so, address, unwanted); return std::string(b.begin(), b.end()); };
    CHECK(cover("fixture://web/a?b=c d") == "web/a?b=c d" && cover("fixture://none").empty() && cover("other://x").empty());
    CHECK_THROWS(cover("fixture://broken"), WorkerError);
    const auto start = Clock::now();
    const auto taken = [&] { return std::chrono::duration<double>(Clock::now() - start).count(); };
    CHECK(cover("fixture://slow", [&] { return taken() > 0.2; }).empty() && taken() < 5);
    CHECK(w.openInput(so, "fixture://local/nothing").subsongs == 1 && taken() < 5);
    CHECK(cover("fixture://next") == "next" && taken() > 5 && taken() < 20);
}

// A DSP opens a dialog for its settings, which are heard at once
static void configuring(const WorkerOptions& opt, const std::string& so) {
    const auto in = noise(44100, 2, 512);
    Raw h(opt);
    Writer chain, first;
    chain.u32(1); chain.str(so); chain.blob(stage(PresetGain).preset); chain.u32(0);
    first.u32(0);
    Writer block;
    block.u32(0);
    block.chunks(in);
    const auto level = [&] { // the first block after a change still ends what was before
        h.reply(h.post(Msg::Process, block.data), Msg::Audio);
        const Bytes b = h.reply(h.post(Msg::Process, block.data), Msg::Audio); Reader r(b); r.f64(); return r.chunks()[0].samples[7] / in[0].samples[7]; };
    h.reply(h.post(Msg::SetChain, chain.data), Msg::Ok);
    CHECK(level() == 1);
    for (const bool ok : {false, true}) {
        const uint32_t open = h.post(Msg::Configure, first.data);
        const auto dialog = h.event(ViewEvent::Dialog);
        CHECK(dialog.view >= kWorkerKeys && dialog.title == "Fixture settings");
        CHECK(h.event(ViewEvent::Controls, dialog.view).controls.size() == 1);
        CHECK(level() == 0.25 && !h.answered(open));
        CHECK_THROWS(h.reply(h.post(Msg::Configure, first.data), Msg::Preset), WorkerError);
        CHECK_THROWS(h.reply(h.post(Msg::SetChain, chain.data), Msg::Ok), WorkerError); // it has to stay
        h.input(dialog.view, ok ? ViewInput::Apply : ViewInput::Close, 5);
        if (ok) CHECK(h.event(ViewEvent::Applied, dialog.view).number == 5);
        const Bytes b = h.reply(open, Msg::Preset);
        Reader r(b);
        r.u32();
        const Bytes preset = r.blob();
        float gain;
        std::memcpy(&gain, preset.data() + kGuidSize, 4);
        CHECK(gain == (ok ? 0.25f : 1.0f) && level() == double(gain));
    }
    CHECK(h.presets.size() == 3);
}

// Settings that a component describes, and the advanced ones, for which it does nothing
static void pages(WorkerOptions opt, const std::string& so) {
    char folder[] = "/tmp/luvar-settings-XXXXXX";
    CHECK(mkdtemp(folder));
    opt.settingsFolder = folder;
    const std::string file = std::string(folder) + "/a.lvt";
    writeTestFile(file, 10, 1);
    const auto settings = [&] {
        WorkerClient w(opt);
        for (auto& [name, value] : w.openInput(so, file).tech) if (name == "settings") return value;
        return std::string();
    };
    CHECK(settings() == "0 0 1");
    std::ofstream(std::string(folder) + "/components.config") << "of the worker for Wine";
    {
        Raw h(opt);
        const auto all = h.described(so);
        CHECK(all.size() == 4 && all[0].kind == Described::Page && all[0].place == (SettingsPage{"Playback", "Decoding", "Fixture page"}));
        CHECK(all[1].kind == Described::Page && all[1].name == "Fixture: Branch" && all[1].place == (SettingsPage{"Advanced", "Decoding", "Fixture: Branch"}));
        CHECK(all[2].kind == Described::Tree && all[2].name == "Fixture library" && all[3].kind == Described::Text && all[3].name == "Fixture lyrics");
        CHECK_THROWS(h.call(Msg::OpenDescribed, Msg::ViewOpened, so, std::string(32, '0')), WorkerError);

        const uint32_t page = h.open(so, "Fixture page");
        CHECK(page && page < kWorkerKeys);
        auto e = h.event(ViewEvent::Controls, page);
        CHECK(e.controls.size() == 11 && !e.changes);
        for (uint32_t i = 0; i < 11; ++i) CHECK(e.controls[i].kind == i + 1 && e.controls[i].help == "help" && e.controls[i].most == 10);
        CHECK(e.controls[8].options == (std::vector<std::string>{"One", "Two"}) && e.controls[10].cells.size() == 6 && e.controls[10].checked == (std::vector<uint8_t>{1, 0, 1}) && e.controls[10].flags == 12);
        const auto heard = [&] { return controlOf(h.event(ViewEvent::Controls, page), "control 3"); };
        h.input(page, ViewInput::Changed, 0, "control 4", "typed");
        e = h.event(ViewEvent::Controls, page); // there are changes now
        CHECK(e.changes && controlOf(e, "control 3") == "changed control 4 typed");
        h.input(page, ViewInput::Changed, 0, "control 4", "refuse");
        h.input(page, ViewInput::Apply, 7);
        const auto refused = h.event(ViewEvent::Applied, page);
        CHECK(refused.number == 7 && refused.problem == "not like this" && heard() == "changed control 4 refuse"); // nothing came for what was typed last
        h.input(page, ViewInput::Checked, 0, "control 11", "", {}, 1, 1);
        CHECK(heard() == "checked control 11 1 on");
        h.input(page, ViewInput::Edited, 0, "control 11", "new", {}, 2, 1);
        CHECK(heard() == "edited control 11 2 1 new");
        h.input(page, ViewInput::Reset);
        CHECK(heard() == "reset");
        h.input(page, ViewInput::Pressed, 0, "control 10");
        CHECK(heard() == "pressed control 10" && h.event(ViewEvent::Show).id == all[2].id);
        std::this_thread::sleep_for(500ms);
        { size_t n = 0; h.wait([&] { n = h.views.size(); return true; }); CHECK(n < 60); } // not one for each refresh()
        h.input(page, ViewInput::Apply, 8);
        const auto applied = h.event(ViewEvent::Applied, page);
        CHECK(applied.number == 8 && applied.problem.empty());
        CHECK(settings() == "7 9 0"); // saved by then
        h.input(page, ViewInput::Close);

        const uint32_t advanced = h.open(so, "Fixture: Branch");
        e = h.event(ViewEvent::Controls, advanced);
        const auto shown = [](const ViewEvent& e) { std::string s; for (auto& c : e.controls) { s += std::to_string(c.kind) + " " + c.label + "=" + c.value; for (auto& o : c.options) s += "," + o; if (c.kind == 7) s += " " + std::to_string(int(c.least)) + ".." + std::to_string(int(c.most)); s += "; "; } return s; };
        std::cout << "     " << shown(e) << "\n";
        CHECK(shown(e) == "8 Fixture: Check=0; 4 Fixture: Text=some text; 1 Fixture: Branch=; 7 Fixture: Number=5 -3..12; 9 Fixture: Branch=1,First,Second; ");
        h.input(advanced, ViewInput::Changed, 0, e.controls[0].id, "1");
        h.input(advanced, ViewInput::Changed, 0, e.controls[1].id, "other");
        h.input(advanced, ViewInput::Changed, 0, e.controls[3].id, "99"); // too large
        h.input(advanced, ViewInput::Changed, 0, e.controls[4].id, "0");
        CHECK(h.event(ViewEvent::Controls, advanced).changes);
        h.input(advanced, ViewInput::Apply, 9);
        CHECK(h.event(ViewEvent::Applied, advanced).problem.empty());
        e = h.event(ViewEvent::Controls, advanced);
        CHECK(!e.changes && shown(e) == "8 Fixture: Check=1; 4 Fixture: Text=other; 1 Fixture: Branch=; 7 Fixture: Number=12 -3..12; 9 Fixture: Branch=0,First,Second; ");
        CHECK(settings() == "7 9 1");
        h.input(advanced, ViewInput::Reset);
        CHECK(shown(h.event(ViewEvent::Controls, advanced)) == "8 Fixture: Check=1; 4 Fixture: Text=some text; 1 Fixture: Branch=; 7 Fixture: Number=5 -3..12; 9 Fixture: Branch=1,First,Second; ");
    }
    { // Two that run at once save what each of them changes
        WorkerClient x(opt), y(opt);
        const auto too = [&](WorkerClient& w) { std::string s; for (auto& [name, value] : w.openInput(so, file).tech) if (name == "settings" || name == "older_too") s += value + "|"; return s; };
        CHECK(too(x) == "7 9 1|0|" && too(y) == "7 9 1|0|");
        for (const auto& [w, name] : {std::pair{&x, "/too5.lvt"}, {&y, "/older3.lvt"}}) {
            writeTestFile(folder + std::string(name), 10, 1);
            w->openInput(so, folder + std::string(name));
            for (auto& v : w->listVisuals(so)) if (v.name == "Fixture switch") w->openVisual(so, v.id); // after which all is saved
        }
        WorkerClient z(opt);
        CHECK(too(z) == "7 3 1|5|");
    }
    std::ifstream wine(std::string(folder) + "/components.config");
    CHECK(std::string(std::istreambuf_iterator<char>(wine), {}) == "of the worker for Wine" && std::filesystem::exists(std::string(folder) + "/native.config"));
    std::filesystem::remove_all(folder);
}

// A library in a tree: what it looks up, menus, and what is given up. It also works with playlists, asks something, and works in
// the background. We are the player
static void library(const WorkerOptions& opt, const std::string& so) {
    using Kind = PlayerCommand;
    Raw h(opt);
    PlayerState s;
    s.active = 1;
    s.number = 1;
    s.lists = {{1, "First", 0, true, false, {}}, {2, "Second", 2, true, true, {}}};
    PlayerState full = s; // what the player says once it is asked what is in the playlists
    full.number = 2;
    full.entries = true;
    full.lists[1].addresses = {{1, {}}};
    full.lists[1].addresses[0].second.path = "fixture://old";
    const uint32_t tree = h.open(so, "Fixture library");

    // Several at once, of which one waits
    h.input(tree, ViewInput::Rows, 1, "abort");
    h.input(tree, ViewInput::Rows, 2);
    const auto rows = h.event(ViewEvent::Rows, tree);
    CHECK(rows.number == 2 && rows.rows.size() == 3 && rows.rows[2].id == "tracks" && rows.rows[2].flags == 3 && rows.rows[2].detail == "detail" && rows.rows[2].picture == "tracks" && rows.problem.empty());
    h.input(tree, ViewInput::Rows, 3, "", "thr");
    CHECK(h.event(ViewEvent::Rows, tree).rows.size() == 1);
    h.input(tree, ViewInput::Rows, 4, "throw");
    CHECK(h.event(ViewEvent::Rows, tree).problem == "the server is closed");
    h.input(tree, ViewInput::Tracks, 5, "", "", {"tracks"});
    const auto tracks = h.event(ViewEvent::Tracks, tree);
    CHECK(tracks.number == 5 && tracks.tracks.size() == 2 && tracks.tracks[0].path == "fixture://web/a" && tracks.tracks[1].path == "/tmp/b.lvt");
    h.input(tree, ViewInput::Picture, 6, "cover", "", {}, 64);
    const auto picture = h.event(ViewEvent::Picture, tree);
    CHECK(picture.number == 6 && std::string(picture.picture.begin(), picture.picture.end()) == "cover64");
    h.input(tree, ViewInput::Picture, 7, "throw");
    CHECK(h.event(ViewEvent::Picture, tree).picture.empty());
    for (uint32_t n = 10; n < 20; ++n) h.input(tree, ViewInput::Rows, n, "abort"); // more than there are threads
    h.input(tree, ViewInput::Rows, 20);
    std::this_thread::sleep_for(200ms);
    h.input(tree, ViewInput::GiveUp, 1);
    for (uint32_t n = 10; n < 20; ++n) h.input(tree, ViewInput::GiveUp, n);
    CHECK(h.event(ViewEvent::Rows, tree).number == 20); // and none of the others
    h.input(tree, ViewInput::Selected, 0, "", "", {"a", "b"});
    h.input(tree, ViewInput::Menu, 8, "", "", {"b"});
    const auto menu = h.event(ViewEvent::Menu, tree);
    CHECK(menu.number == 8 && menu.menu.size() == 4 && menu.menu[0].text == "b" && menu.menu[0].flags == 2 && menu.menu[1].entries.size() == 1 && menu.menu[1].entries[0].text == "b" && menu.menu[2].flags == 4);
    h.input(tree, ViewInput::Command, 0, "first", "", {"b"});
    const auto status = h.event(ViewEvent::Status, tree);
    CHECK(status.title == "Done <that>" && status.changes);
    CHECK(h.event(ViewEvent::RowsChanged, tree).id == "first");
    h.input(tree, ViewInput::Command, 0, "fails", "", {"b"}); // the user reads why
    const auto problem = h.event(ViewEvent::Dialog);
    CHECK(problem.title == "Error" && h.event(ViewEvent::Controls, problem.view).controls[0].label == "this fails");
    h.input(problem.view, ViewInput::Close);

    // Then what the component does by itself, once it knows of the player
    h.setPlayer(s);
    CHECK(h.wait([&] { return !h.commands.empty(); }));
    CHECK(h.commands[0].kind == Kind::Entries);
    h.setPlayer(full);
    const auto wait = [&](size_t n) { CHECK(h.wait([&] { return h.commands.size() >= n + 1; })); std::vector<PlayerCommand> c; h.wait([&] { c = h.commands; return true; }); c.erase(c.begin()); return c; };
    const auto first = wait(8);
    const std::vector<uint32_t> kinds{Kind::Create, Kind::Insert, Kind::Erase, Kind::Insert, Kind::Rename, Kind::Activate, Kind::Focus, Kind::Play};
    for (size_t i = 0; i < kinds.size(); ++i) CHECK(first[i].kind == kinds[i] && first[i].list == first[0].list);
    const uint32_t key = first[0].list;
    CHECK(key >= kWorkerKeys && first[0].name == "Old" && first[4].name == "New" && first[7].index == 1);
    CHECK(first[3].tracks.size() == 2 && first[3].tracks[0].path == "fixture://web/a" && first[3].tracks[0].length == 7 && first[3].tracks[1].path == "/tmp/b.lvt");
    s.entries = true;
    s.number = 3;
    s.lists.push_back({key, "New", 2, true, true, {}});
    s.active = s.playing = key;
    s.index = 1;
    s.on = s.canSeek = true;
    s.track.path = "/tmp/b.lvt";
    s.track.known = true;
    s.track.length = 7;
    s.track.tags = {{"TITLE", "Played"}, {"Artist", "Someone"}};
    s.commands = 8;
    h.setPlayer(s);
    const auto question = h.event(ViewEvent::Dialog);
    CHECK(question.title == "Fixture question");
    const auto text = h.event(ViewEvent::Controls, question.view);
    CHECK(text.controls.size() == 1 && text.controls[0].label == "Sure?");
    h.input(question.view, ViewInput::Apply, 1);
    const auto progress = h.event(ViewEvent::Dialog);
    CHECK(progress.title == "Fixture work" && progress.view > question.view);
    CHECK(h.event(ViewEvent::Closed, progress.view).view == progress.view); // it is done
    const auto last = wait(12);
    CHECK(last[8].kind == Kind::Seek && last[8].seconds == 3 && last[9].kind == Kind::Help && last[10].kind == Kind::Preferences && last[10].name == "Playback\nDecoding\nFixture page");
    CHECK(last[11].kind == Kind::Rename && last[11].name == "Worked");
    CHECK(h.event(ViewEvent::Closed, tree).view == tree);

    // One that is closed while it waits, and a window with what plays
    const uint32_t again = h.open(so, "Fixture library"), lyrics = h.open(so, "Fixture lyrics");
    h.input(again, ViewInput::Rows, 30, "abort");
    h.input(again, ViewInput::Close);
    auto lines = h.event(ViewEvent::Lines, lyrics);
    CHECK(lines.title == "nothing: Played" && lines.lines.size() == 2 && lines.lines[0].from == -1 && lines.lines[1].from == 0 && lines.lines[1].text == "second" && lines.lines[1].below == "below");
    ++s.number;
    s.started = 2;
    s.commands = kEnd;
    s.track.path = "/music/c.flac";
    h.setPlayer(s);
    CHECK(h.event(ViewEvent::Lines, lyrics).title == "file:///music/c.flac: Played");
    h.input(lyrics, ViewInput::Command, 0, "entries"); // it asks once more, later
    CHECK(h.event(ViewEvent::Lines, lyrics).title == ": Played");
    h.input(lyrics, ViewInput::Command, 0, "close");
    CHECK(h.event(ViewEvent::Closed, lyrics).view == lyrics);
    const auto t = Clock::now();
    CHECK(h.end() == 0 && Clock::now() - t < 3s);
}

// An entry that was selected, and has another place by the time the component asks what is in the playlist
static void movedEntries(const WorkerOptions& opt, const std::string& so) {
    Raw h(opt);
    const auto track = [](const char* path) { TrackData t; t.path = path; return t; };
    PlayerState s;
    s.active = s.number = 1;
    s.lists = {{1, "First", 2, true, true, {}}};
    s.chooses = true;
    s.chosen = {{1, track("fixture://one")}};
    const uint32_t lyrics = h.open(so, "Fixture lyrics");
    h.event(ViewEvent::Lines, lyrics);
    h.setPlayer(s);
    h.input(lyrics, ViewInput::Command, 0, "entries");
    CHECK(h.wait([&] { return std::any_of(h.commands.begin(), h.commands.end(), [](auto& c) { return c.kind == PlayerCommand::Entries; }); }));
    s.number = 2;
    s.entries = true;
    s.chooses = false;
    s.chosen.clear();
    s.lists[0].more = false;
    s.lists[0].addresses = {{0, track("fixture://one")}, {1, track("fixture://two")}};
    h.setPlayer(s);
    const auto title = h.event(ViewEvent::Lines, lyrics).title;
    if (title != "fixture://one;fixture://two;") std::cerr << "entries: " << title << "\n";
    CHECK(title == "fixture://one;fixture://two;");
    CHECK(h.end() == 0);
}

// What authors begin with
static void example(const WorkerOptions& opt, const std::string& so) {
    CHECK(g_dsps.size() == 1 && g_dsps[0].name == "Example gain" && g_dsps[0].hasConfig);
    const auto in = noise(44100, 2, 512);
    Raw h(opt);
    Writer chain, first, block;
    chain.u32(1); chain.str(so); chain.blob(g_dsps[0].defaultPreset); chain.u32(0);
    first.u32(0);
    block.u32(0);
    block.chunks(in);
    const auto level = [&] {
        h.reply(h.post(Msg::Process, block.data), Msg::Audio);
        const Bytes b = h.reply(h.post(Msg::Process, block.data), Msg::Audio);
        Reader r(b);
        r.f64();
        return r.chunks()[0].samples[7] / in[0].samples[7];
    };
    const auto near = [](double a, double b) { return std::fabs(a - b) < 1e-4; };
    h.reply(h.post(Msg::SetChain, chain.data), Msg::Ok);
    CHECK(level() == 1);
    for (const bool ok : {false, true}) {
        const uint32_t open = h.post(Msg::Configure, first.data);
        const auto dialog = h.event(ViewEvent::Dialog);
        const auto shown = h.event(ViewEvent::Controls, dialog.view);
        CHECK(shown.controls.size() == 3 && controlOf(shown, "gain") == "0" && shown.controls[0].least == -20);
        h.input(dialog.view, ViewInput::Changed, 0, "gain", "-6");
        int tries = 0; // what is heard does not wait for the dialog
        while (!near(level(), 0.501187)) { CHECK(++tries < 500); std::this_thread::sleep_for(10ms); }
        h.input(dialog.view, ok ? ViewInput::Apply : ViewInput::Close, 5);
        h.reply(open, Msg::Preset);
        CHECK(near(level(), ok ? 0.501187 : 1)); // by now it is settled
    }
    // Its button, without and with something to hear
    double peak = 0;
    for (const auto v : in[0].samples) peak = std::max(peak, double(std::fabs(v)));
    h.post(Msg::Configure, first.data);
    const auto dialog = h.event(ViewEvent::Dialog);
    for (const bool plays : {false, true}) {
        h.input(dialog.view, ViewInput::Pressed, 0, "measure");
        ViewEvent e;
        const auto shows = [&](const char* text) { do e = h.event(ViewEvent::Controls, dialog.view); while (std::none_of(e.controls.begin(), e.controls.end(), [&](auto& c) { return c.kind == 3 && c.label.rfind(text, 0) == 0; })); };
        shows("Listening");
        for (int i = 0; plays && i < 10; ++i, std::this_thread::sleep_for(10ms)) level();
        shows(plays ? "The loudest was" : "There is nothing to hear");
    }
    CHECK(std::fabs(level() * peak - 1) < 0.01);
}

// Settings that a file beside the component describes: tests/described
static const ViewControl& controlIn(const ViewEvent& e, const std::string& id) { for (auto& c : e.controls) if (c.id == id) return c; std::cerr << "no " << id << "\n"; std::exit(1); }
static void described(WorkerOptions opt, const std::string& so) {
    char folder[] = "/tmp/luvar-described-XXXXXX";
    CHECK(mkdtemp(folder));
    opt.settingsFolder = folder;
    const auto known = [&](Raw& h) { const Bytes b = h.call(Msg::ListDsps, Msg::DspList, so); const std::string s(b.begin(), b.end()); return s; };
    const auto knows = [&](Raw& h, const std::string& what) { const bool yes = known(h).find(what) != std::string::npos; if (!yes) std::cerr << known(h) << "\n"; return yes; };
    const std::string before = "1 3 some words 0.25 44100 slow | 0 7 older words 0.50", after = "0 5000000000 \xC3\x9C 0.30 48000 fast | 1 -2 other 1.50";
    {
        Raw h(opt);
        const auto all = h.described(so);
        CHECK(knows(h, before)); // nothing changed while it was found out what there is
        CHECK(all.size() == 4 && all[0].name == "Described" && all[0].place == (SettingsPage{"Playback", "Decoding", "Described"}) && all[1].name == "Buttons" && all[2].name == "Lists" && all[3].name == "Problems in foo_described_settings.qml");
        const auto problems = h.event(ViewEvent::Controls, h.open(so, all[3].name));
        std::string said;
        for (auto& c : problems.controls) said += c.label + "\n";
        std::cout << said;
        for (const char* p : {"line 10: another element has the same setting", "line 31: the component has no setting with the GUID", "line 32: this setting is a text", "line 33: this setting has 4 bytes, and its type has 8", "line 47: the component has no luvar::button for nobody", "line 59: the component has no luvar::choices for absent, and there are no options", "line 67: the preset of this DSP has only 9 bytes",
                "qml: the function for the button unused is there twice", "qml: the function for the button unused has no such button in Buttons", "qml: after_apply belongs to no page or dialog with the GUID"}) CHECK(said.find(p) != std::string::npos);
        CHECK(problems.controls.size() == 10);

        const uint32_t page = h.open(so, "Described");
        auto e = h.event(ViewEvent::Controls, page);
        const auto shown = [](const ViewEvent& e) { std::string s; for (auto& c : e.controls) s += (c.kind == 1 || c.id[0] == '#' ? c.label : c.id) + "=" + c.value + (c.flags & 1 ? " off" : "") + ", "; return s; };
        const std::string first = "on=1, words=some words, Numbers=, count=3, level=0.25, rate=0, mode=0 off, Older=, older_on=0, older_count=7, older_words=older words, older_level=0.5, More=https://example.org/, Wrong=, ";
        std::cout << "     " << shown(e) << "\n";
        CHECK(shown(e) == first && !e.changes && controlIn(e, "count").most == 5e9 && controlIn(e, "count").suffix == "times" && controlIn(e, "on").help == "what it is" && controlIn(e, "rate").options.size() == 2 && controlIn(e, "mode").flags == 3);
        h.input(page, ViewInput::Changed, 0, "on", "0");
        e = h.event(ViewEvent::Controls, page);
        CHECK(e.changes && shown(e) == "on=0, words=some words off, Older=, older_on=0, older_count=7, older_words=older words, older_level=0.5, More=https://example.org/, Wrong=, ");
        h.input(page, ViewInput::Changed, 0, "on", "1");
        CHECK(!h.event(ViewEvent::Controls, page).changes);
        CHECK(knows(h, before)); // not before Apply
        for (auto [id, value] : {std::pair{"rate", "1"}, {"on", "0"}, {"words", "\xC3\x9C"}, {"count", "5000000000"}, {"level", "0.30"}, {"mode", "1"}, {"older_on", "1"}, {"older_count", "-2"}, {"older_words", "other"}, {"older_level", "1.5"}, {"nothing", "1"}})
            h.input(page, ViewInput::Changed, 0, id, value);
        h.input(page, ViewInput::Apply, 4);
        CHECK(h.event(ViewEvent::Applied, page).problem.empty() && knows(h, after)); // the component itself knows at once
        h.input(page, ViewInput::Close);
        CHECK(!h.end());
    }
    {
        Raw h(opt);
        CHECK(knows(h, after)); // and the next time
        const uint32_t page = h.open(so, "Described");
        auto e = h.event(ViewEvent::Controls, page);
        CHECK(!e.changes && controlOf(e, "count") == "5000000000" && controlOf(e, "level") == "0.3" && controlOf(e, "rate") == "1" && controlOf(e, "mode") == "1" && controlOf(e, "older_words") == "other" && controlOf(e, "older_level") == "1.5");
        h.input(page, ViewInput::Reset);
        e = h.event(ViewEvent::Controls, page);
        CHECK(e.changes && controlOf(e, "on") == "1" && knows(h, after));
        h.input(page, ViewInput::Apply, 5);
        CHECK(h.event(ViewEvent::Applied, page).problem.empty() && knows(h, before));
    }
    std::filesystem::remove_all(folder);
    // Without the file, and with one that is none
    CHECK(mkdtemp(strcpy(folder, "/tmp/luvar-described-XXXXXX")));
    const std::string other = std::string(folder) + "/foo_described_settings.so";
    std::filesystem::copy_file(so, other);
    { Raw h(opt); CHECK(h.described(other).empty()); }
    std::ofstream(std::string(folder) + "/foo_described_settings.qml") << "import QtQuick 2.0\nRectangle { color: \"red\" }";
    { Raw h(opt); const auto all = h.described(other); CHECK(all.size() == 1 && h.event(ViewEvent::Controls, h.open(other, all[0].name)).controls.size() == 2); }
    std::filesystem::remove_all(folder);
}
static void describedButtons(WorkerOptions opt, const std::string& so) {
    char folder[] = "/tmp/luvar-described-XXXXXX";
    CHECK(mkdtemp(folder));
    opt.settingsFolder = folder;
    const auto until = [](Raw& h, uint32_t view, auto is) { for (;;) { auto e = h.event(ViewEvent::Controls, view); if (is(e)) return e; } }; // or h.event() ends the test
    const auto says = [](const ViewEvent& e, const char* id, const std::string& text, bool warning = false) { const ViewControl c = controlIn(e, id); return c.kind == 3 && c.label == text && c.flags == (warning ? 34u : 2u); };
    const auto off = [](const ViewEvent& e, const char* id) { return (controlIn(e, id).flags & 1) != 0; };
    const auto knows = [&](Raw& h, const std::string& what) { const Bytes b = h.call(Msg::ListDsps, Msg::DspList, so); const std::string s(b.begin(), b.end()); const bool yes = s.find(what) != std::string::npos; if (!yes) std::cerr << s << "\n"; return yes; };
    {
        Raw h(opt);
        h.described(so);
        uint32_t page = h.open(so, "Buttons");
        auto e = h.event(ViewEvent::Controls, page);
        std::vector<std::string> ids;
        for (auto& c : e.controls) ids.push_back(c.id);
        CHECK(ids == (std::vector<std::string>{"server", "times", "test", "broken", "#said2", "slow", "#said4", "change", "#said5"}) && says(e, "#said2", "") && controlIn(e, "broken").flags == 2 && !e.changes);

        // It saves first, which also runs what comes after Apply
        h.input(page, ViewInput::Changed, 0, "server", "other");
        h.input(page, ViewInput::Pressed, 0, "test");
        e = until(h, page, [&](auto& e) { return says(e, "#said2", "kept other, shown other"); });
        CHECK(!e.changes && !off(e, "test") && knows(h, "| other gone applied 1 "));
        // If that fails, it does not run
        h.input(page, ViewInput::Changed, 0, "server", "refused");
        h.input(page, ViewInput::Pressed, 0, "test");
        e = until(h, page, [&](auto& e) { return says(e, "#said2", "This server is refused", true); });
        CHECK(!off(e, "test"));
        h.input(page, ViewInput::Apply, 7);
        CHECK(h.event(ViewEvent::Applied, page).problem == "This server is refused");

        // A question: no, and yes
        for (const bool yes : {false, true}) {
            h.input(page, ViewInput::Pressed, 0, "broken");
            const auto dialog = h.event(ViewEvent::Dialog);
            CHECK(dialog.title == "Buttons" && h.event(ViewEvent::Controls, dialog.view).controls.at(0).label == "Break it?");
            until(h, page, [&](auto& e) { return off(e, "broken"); });
            h.input(dialog.view, yes ? ViewInput::Apply : ViewInput::Close, 8);
            e = until(h, page, [&](auto& e) { return !off(e, "broken"); });
            CHECK(says(e, "#said2", yes ? "It is broken" : "This server is refused", true));
        }

        // What it sets is a change like one of the user, and within the limits. An element that is not there is a mistake
        h.input(page, ViewInput::Pressed, 0, "change");
        e = until(h, page, [&](auto& e) { return says(e, "#said5", "this window has no value with the id gone", true); });
        CHECK(e.changes && controlOf(e, "server") == "second" && controlOf(e, "times") == "99" && knows(h, "| refused "));

        // Another press changes nothing while it runs. Others go on, and closing the window stops it
        h.input(page, ViewInput::Pressed, 0, "slow");
        h.input(page, ViewInput::Pressed, 0, "slow");
        e = until(h, page, [&](auto& e) { return says(e, "#said4", "Working"); });
        CHECK(off(e, "slow") && !off(e, "test"));
        h.input(page, ViewInput::Pressed, 0, "test");
        until(h, page, [&](auto& e) { return says(e, "#said2", "kept second, shown second"); });
        h.input(page, ViewInput::Close);
        for (int i = 0; !knows(h, " aborted 1"); ++i) { CHECK(i < 500); std::this_thread::sleep_for(10ms); }
        // A question that outlives its window
        page = h.open(so, "Buttons");
        h.input(page, ViewInput::Pressed, 0, "broken");
        const auto dialog = h.event(ViewEvent::Dialog);
        h.input(page, ViewInput::Close);
        h.input(dialog.view, ViewInput::Apply, 9);
        CHECK(h.event(ViewEvent::Applied, dialog.view).problem.empty() && knows(h, " aborted 1"));
        // And the end of the process
        const std::string mark = std::string(folder) + "/stopped";
        page = h.open(so, "Buttons");
        h.input(page, ViewInput::Changed, 0, "server", mark);
        h.input(page, ViewInput::Pressed, 0, "slow");
        until(h, page, [&](auto& e) { return says(e, "#said4", "Working"); });
        h.call(Msg::ListDsps, Msg::DspList, so);
        CHECK(!h.end() && std::filesystem::exists(mark));
    }
    std::filesystem::remove_all(folder);
}
// Choices that the component fills, and other languages
static void describedLists(WorkerOptions opt, const std::string& so) {
    char folder[] = "/tmp/luvar-described-XXXXXX";
    CHECK(mkdtemp(folder));
    opt.settingsFolder = folder;
    const auto until = [](Raw& h, uint32_t view, auto is) { for (;;) { auto e = h.event(ViewEvent::Controls, view); if (is(e)) return e; } };
    const auto knows = [&](Raw& h, const std::string& what) { const Bytes b = h.call(Msg::ListDsps, Msg::DspList, so); return std::string(b.begin(), b.end()).find(what) != std::string::npos; };
    using Names = std::vector<std::string>;
    {
        Raw h(opt);
        h.described(so);
        uint32_t page = h.open(so, "Lists");
        // First only what is kept, then all. What is kept stays, though it is not among them
        auto e = h.event(ViewEvent::Controls, page);
        CHECK(controlIn(e, "library").options == Names{"gone"} && controlOf(e, "library") == "0" && controlIn(e, "library").flags & 1);
        e = until(h, page, [&](auto& e) { return controlIn(e, "library").options.size() == 5 && controlIn(e, "device").options.size() == 2; });
        CHECK(controlIn(e, "library").options == (Names{"All", "None", "Number 1", "gone", "gone"}) && controlOf(e, "library") == "4" && !(controlIn(e, "library").flags & 1) && !e.changes);
        CHECK(controlOf(e, "device") == "1" && controlIn(e, "#said0").label.empty() && controlIn(e, "size").options == (Names{"Small", "Large"}) && controlOf(e, "size") == "1");
        // One is chosen. What depends on it, and what is no entry of the component
        h.input(page, ViewInput::Changed, 0, "library", "4");
        h.input(page, ViewInput::Changed, 0, "library", "99");
        h.input(page, ViewInput::Changed, 0, "library", "1");
        e = until(h, page, [&](auto& e) { return controlOf(e, "library") == "1"; });
        CHECK(e.changes && controlIn(e, "library").options.size() == 4 && controlIn(e, "device").flags & 1);
        h.input(page, ViewInput::Changed, 0, "device", "0");
        h.input(page, ViewInput::Changed, 0, "library", "0");
        // Apply asks again, the button as well, which stops the one before. "size" is no such list
        h.input(page, ViewInput::Apply, 3);
        CHECK(h.event(ViewEvent::Applied, page).problem.empty() && knows(h, " 1 some words ") && knows(h, "| first all "));
        until(h, page, [&](auto& e) { return controlIn(e, "#said0").label == "Looking"; });
        h.input(page, ViewInput::Pressed, 0, "again");
        bool refused = false;
        e = until(h, page, [&](auto& e) { refused |= controlIn(e, "#said3").label == "this window has no luvar::choices with the id size"; return refused && controlIn(e, "library").options[2] == "Number 3"; });
        CHECK(controlIn(e, "#said0").label.empty() && controlIn(e, "library").options == (Names{"All", "None", "Number 3", "all"}) && controlOf(e, "library") == "0" && !e.changes);
        for (int i = 0; !knows(h, " aborted 1"); ++i) { CHECK(i < 500); std::this_thread::sleep_for(10ms); }
        // If it fails, the entries stay
        h.input(page, ViewInput::Pressed, 0, "again");
        e = until(h, page, [&](auto& e) { return controlIn(e, "#said0").label == "No answer"; });
        CHECK(controlIn(e, "#said0").flags == 34 && controlIn(e, "library").options.size() == 4);
        h.input(page, ViewInput::Pressed, 0, "again");
        until(h, page, [&](auto& e) { return controlIn(e, "#said0").label.empty() && controlIn(e, "library").options[2] == "Number 5"; });

        // Another language, from then on
        CHECK(controlIn(e, "german").label == "In German" && controlIn(e, "again").label == "Again");
        h.input(page, ViewInput::Pressed, 0, "german");
        h.input(h.event(ViewEvent::Dialog).view, ViewInput::Apply, 4);
        e = until(h, page, [&](auto& e) { return controlIn(e, "german").label == "Auf Deutsch" && !(controlIn(e, "german").flags & 1); });
        CHECK(controlIn(e, "library").label == "Bibliothek:" && controlIn(e, "library").help == "Welche" && controlIn(e, "device").label == "Device:" && controlIn(e, "size").options == (Names{"Small", "Gro\xC3\x9F"}) && controlIn(e, "again").label == "Again");
        h.input(page, ViewInput::Pressed, 0, "german");
        const auto dialog = h.event(ViewEvent::Dialog);
        CHECK(dialog.title == "Listen" && h.event(ViewEvent::Controls, dialog.view).controls.at(0).label == "Wirklich?");
        h.input(dialog.view, ViewInput::Close);
        CHECK(h.described(so).at(2).name == "Listen");
        h.input(page, ViewInput::Close);
        CHECK(!h.end());
    }
    std::filesystem::remove_all(folder);
}
static void describedDialog(const WorkerOptions& opt, const std::string& so) {
    CHECK(g_dsps.size() == 1 && g_dsps[0].hasConfig);
    const auto in = noise(44100, 2, 512);
    Raw h(opt);
    Writer chain, first, block;
    chain.u32(1); chain.str(so); chain.blob(g_dsps[0].defaultPreset); chain.u32(0);
    first.u32(0);
    block.u32(0);
    block.chunks(in);
    const auto levels = [&] { // left and right
        h.reply(h.post(Msg::Process, block.data), Msg::Audio);
        const Bytes b = h.reply(h.post(Msg::Process, block.data), Msg::Audio);
        Reader r(b);
        r.f64();
        const auto out = r.chunks()[0];
        return std::pair{std::round(out.samples[8] / in[0].samples[8] * 1000) / 1000, std::round(out.samples[7] / in[0].samples[7] * 1000) / 1000};
    };
    const auto becomes = [&](double left, double right) { for (int i = 0; i < 300; ++i) { if (levels() == std::pair{left, right}) return true; std::this_thread::sleep_for(10ms); } return false; };
    h.reply(h.post(Msg::SetChain, chain.data), Msg::Ok);
    CHECK(becomes(1, 1));
    for (const bool ok : {false, true}) {
        const uint32_t open = h.post(Msg::Configure, first.data);
        const auto dialog = h.event(ViewEvent::Dialog);
        auto e = h.event(ViewEvent::Controls, dialog.view);
        CHECK(dialog.title == "Described DSP" && e.controls.size() == 5 && controlOf(e, "gain") == "1" && controlOf(e, "off") == "0" && controlOf(e, "channel") == "0");
        h.input(dialog.view, ViewInput::Pressed, 0, "louder");
        CHECK(becomes(2, 2));
        while (controlOf(e, "gain") != "2" || controlIn(e, "#said3").label != "Louder") e = h.event(ViewEvent::Controls, dialog.view);
        h.input(dialog.view, ViewInput::Changed, 0, "gain", "0.50");
        CHECK(becomes(0.5, 0.5));
        h.input(dialog.view, ViewInput::Changed, 0, "channel", "1");
        CHECK(becomes(0.5, 1));
        h.input(dialog.view, ViewInput::Changed, 0, "off", "1");
        CHECK(becomes(1, 1));
        h.input(dialog.view, ViewInput::Changed, 0, "off", "0");
        h.input(dialog.view, ok ? ViewInput::Apply : ViewInput::Close, 5);
        h.reply(open, Msg::Preset);
        CHECK(ok ? becomes(0.5, 1) : becomes(1, 1));
    }
}

int main(int argc, char** argv) {
    CHECK(argc == 4);
    WorkerOptions opt;
    opt.command = {std::filesystem::absolute(argv[1])};
    opt.native = true;
    opt.callTimeout = 30s; // sanitizers are slow
    const std::string so = std::filesystem::absolute(argv[2]), test = argv[3];
    g_dsps = WorkerClient(opt).listDsps(so);
    if (test == "dsps") dsps(opt, so);
    else if (test == "decoding") { // a request for something on the web is sent at once, even if its answer is then left to the player
        WorkerClient* worker = nullptr;
        WorkerClient c(opt, {}, {}, {}, {}, [&](SourceQuestion q) {
            if (q.kind != SourceQuestion::Web) return;
            SourceAnswer a;
            a.number = q.number;
            a.status = "200 OK";
            worker->answer(a);
        });
        worker = &c;
        decoding(c, so);
    }
    else if (test == "tracks") onTracks(opt, so);
    else if (test == "in_menus") inMenus(opt, so);
    else if (test == "in_library") inLibrary(opt, so);
    else if (test == "switching") switching(opt, so, stage(Gain), stage(Hold));
    else if (test == "folders") folders(opt, so);
    else if (test == "covers") covers(opt, so);
    else if (test == "listening") listening(opt, so);
    else if (test == "configuring") configuring(opt, so);
    else if (test == "pages") pages(opt, so);
    else if (test == "library") library(opt, so);
    else if (test == "moved_entries") movedEntries(opt, so);
    else if (test == "crashes") crashes(opt, so);
    else if (test == "ending") ending(opt, so);
    else if (test == "example") example(opt, so);
    else if (test == "described") described(opt, so);
    else if (test == "described_buttons") describedButtons(opt, so);
    else if (test == "described_lists") describedLists(opt, so);
    else if (test == "described_dialog") describedDialog(opt, so);
    else CHECK(!"no such test");
    std::cout << "ok   " << test << std::endl;
}
