#include "check.h"
#include "components/archive.h"
#include "components/components.h"
#include "components/take_over.h"

#include <zlib.h>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <thread>

using namespace lv;
using namespace lv::components;
namespace fs = std::filesystem;

static fs::path g_dir;

static void number(std::string& s, uint32_t v, int size) { for (int i = 0; i < size; ++i) s += char(v >> (8 * i)); }
static std::string dll(bool wide) { // as much of one as is looked at
    std::string s = "MZ";
    s.resize(0x3C);
    number(s, 0x40, 4);
    s += std::string("PE\0\0", 4);
    number(s, wide ? 0x8664 : 0x14C, 2);
    return s + std::string(500, 'x');
}
static std::string library(uint16_t machine = 0) { // as much of a .so as is looked at; 0: for this computer
    std::string s("\x7F" "ELF\2\1\1", 7);
    s.resize(16);
    number(s, 3, 2);
#ifdef __aarch64__
    number(s, machine ? machine : 183, 2);
#else
    number(s, machine ? machine : 62, 2);
#endif
    return s + std::string(500, 'x');
}
struct Entry { std::string name, data; bool packed = true; };
static std::string zip(const std::vector<Entry>& entries, const std::string& comment = "") {
    std::string out, list;
    for (auto& e : entries) {
        std::string data = e.data;
        if (e.packed) {
            data.resize(e.data.size() + 100);
            z_stream z{};
            CHECK(deflateInit2(&z, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK);
            z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(e.data.data()));
            z.avail_in = uInt(e.data.size());
            z.next_out = reinterpret_cast<Bytef*>(data.data());
            z.avail_out = uInt(data.size());
            CHECK(deflate(&z, Z_FINISH) == Z_STREAM_END);
            data.resize(z.total_out);
            deflateEnd(&z);
        }
        std::string common;
        number(common, e.packed ? 8 : 0, 2);
        number(common, 0, 4);
        number(common, uint32_t(crc32(0, reinterpret_cast<const Bytef*>(e.data.data()), uInt(e.data.size()))), 4);
        number(common, uint32_t(data.size()), 4);
        number(common, uint32_t(e.data.size()), 4);
        number(common, uint32_t(e.name.size()), 2);
        number(list, 0x02014b50, 4);
        number(list, 20, 4);
        number(list, 0, 2);
        list += common;
        number(list, 0, 2); number(list, 0, 2); number(list, 0, 2); number(list, 0, 2); number(list, 0, 4);
        number(list, uint32_t(out.size()), 4);
        list += e.name;
        number(out, 0x04034b50, 4);
        number(out, 20, 2);
        number(out, 0, 2);
        out += common;
        number(out, 0, 2);
        out += e.name + data;
    }
    const size_t at = out.size();
    out += list;
    number(out, 0x06054b50, 4);
    number(out, 0, 4);
    number(out, uint32_t(entries.size()), 2);
    number(out, uint32_t(entries.size()), 2);
    number(out, uint32_t(list.size()), 4);
    number(out, uint32_t(at), 4);
    number(out, uint32_t(comment.size()), 2);
    return out + comment;
}
static std::string file(const std::string& name, const std::string& data) {
    std::ofstream(g_dir / name, std::ios::binary) << data;
    return (g_dir / name).string();
}
static std::string content(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }

static void archive() {
    const fs::path to = g_dir / "out";
    fs::create_directories(to);
    const std::string text(5000, 'a');
    const std::string good = zip({{"a.txt", text}, {"x64\\b.bin", "stored", false}, {"empty", ""}, {"folder/", "", false}}, "a comment");
    unpackZip(file("good.zip", good), to.string());
    CHECK(content(to / "a.txt") == text && content(to / "x64/b.bin") == "stored" && fs::file_size(to / "empty") == 0);

    for (auto* name : {"../out.txt", "/tmp/out.txt", "a/../../out.txt", "..\\out.txt"})
        CHECK_THROWS(unpackZip(file("bad.zip", zip({{name, "x"}})), to.string()), std::runtime_error);
    CHECK(!fs::exists(g_dir / "out.txt"));
    // Nothing that is cut short (before the comment) or changed crashes it or is taken for whole
    for (size_t n = 0; n < good.size() - 9; n += 7) CHECK_THROWS(unpackZip(file("bad.zip", good.substr(0, n)), to.string()), std::runtime_error);
    for (size_t n = 0; n < good.size(); ++n) {
        std::string bad = good;
        bad[n] = char(bad[n] ^ 0x5A);
        try { unpackZip(file("bad.zip", bad), to.string()); } catch (const std::exception&) {}
    }
    std::string wrong = good;
    wrong[60] = char(wrong[60] ^ 1); // in the packed text
    CHECK_THROWS(unpackZip(file("bad.zip", wrong), to.string()), std::runtime_error);
}

static void store() {
    Store s((g_dir / "components").string());
    CHECK(s.list().empty());
    const Component c = s.install(file("Some name 1.0.fb2k-component", zip({{"helper.dll", dll(false)}, {"foo_test.dll", dll(false)}, {"x64/foo_test.dll", dll(true)}, {"readme.txt", "1.0"}, {"data/a.txt", "a"}, {"x64/readme.txt", "64"}})));
    CHECK(c.name == "foo_test" && c.kind == Kind::Wine64 && !c.both && c.path == (g_dir / "components/foo_test/x64/foo_test.dll").string());
    // Its files are beside it, as with the original, unless it has its own there
    CHECK(content(g_dir / "components/foo_test/x64/data/a.txt") == "a" && content(g_dir / "components/foo_test/x64/readme.txt") == "64" && !fs::exists(g_dir / "components/foo_test/x64/helper.dll"));
    fs::remove_all(g_dir / "components/foo_test/x64/data"); // as if it moved them
    CHECK(s.list().size() == 1 && !fs::exists(g_dir / "components/foo_test/x64/data") && content(g_dir / "components/foo_test/data/a.txt") == "a");
    // A newer version takes its place, with nothing of the old one left
    const Component narrow = s.install(file("foo_test-2.zip", zip({{"foo_test.dll", dll(false)}})));
    CHECK(narrow.kind == Kind::Wine32 && s.list().size() == 1 && !fs::exists(g_dir / "components/foo_test/readme.txt"));
    CHECK(s.install(file("foo_other.dll", dll(true))).name == "foo_other" && s.list().size() == 2 && s.list()[0].name == "foo_other");
    CHECK_THROWS(s.install(file("foo_none.zip", zip({{"readme.txt", "x"}}))), std::runtime_error);
    CHECK_THROWS(s.install(file("foo_text.dll", "text")), std::runtime_error);
    CHECK_THROWS(s.install(file("..dll", dll(true))), std::runtime_error);
    CHECK_THROWS(s.install(file("...dll", dll(true))), std::runtime_error);
    CHECK(s.list().size() == 2);
    CHECK_THROWS(s.remove("../components"), std::runtime_error);
    s.remove("foo_test");
    CHECK(s.list().size() == 1);
    size_t left = 0;
    for ([[maybe_unused]] auto& e : fs::directory_iterator(g_dir / "components")) ++left;
    CHECK(left == 1); // no temporary folders
}

static void nativeOnes() {
#ifdef __aarch64__
    const std::string platform = "linux-aarch64/";
#else
    const std::string platform = "linux-x86_64/";
#endif
    fs::create_directories(g_dir / "included/foo_ours");
    std::ofstream(g_dir / "included/foo_ours/foo_ours.so", std::ios::binary) << library();
    Store s((g_dir / "with-native").string(), {(g_dir / "included").string(), (g_dir / "none").string()});
    CHECK(s.list().size() == 1 && s.list()[0].name == "foo_ours" && s.list()[0].kind == Kind::Native && s.list()[0].included && !s.list()[0].both);
    // One archive for all systems. The version for Windows is used until the user says otherwise
    const std::string all = file("foo_all.fb2k-component", zip({{"foo_all.dll", dll(false)}, {"x64/foo_all.dll", dll(true)}, {platform + "foo_all.so", library()}, {"mac/foo_all.component", "x"}}));
    const Component a = s.install(all);
    CHECK(a.kind == Kind::Wine64 && a.both && !a.included && !fs::exists(g_dir / "with-native/foo_all/x64" / platform));
    const auto chosen = s.list({"foo_all"});
    CHECK(chosen.size() == 2 && chosen[0].kind == Kind::Native && chosen[0].both && !chosen[0].included && chosen[0].path == (g_dir / "with-native/foo_all" / (platform + "foo_all.so")).string());
    // A version for Windows beside ours, and what is left without it
    CHECK(s.install(file("foo_ours.dll", dll(true))).kind == Kind::Wine64 && s.list().size() == 2);
    CHECK(s.list({"foo_ours"})[1].included && s.list({"foo_ours"})[1].both && s.list({"foo_ours"})[1].kind == Kind::Native);
    s.remove("foo_ours");
    CHECK(s.list()[1].kind == Kind::Native && s.list()[1].included && !s.list()[1].both);
    // A native one that was installed goes before ours, and none for another computer is taken
    file("foo_ours.qml", "Page {}"); // describes its windows, and goes with it
    CHECK(!s.install(file("foo_ours.so", library())).included && s.list().size() == 2);
    CHECK(std::filesystem::exists(std::filesystem::path(s.list().back().path).replace_extension(".qml")));
    CHECK_THROWS(s.install(file("foo_far.so", library(8))), std::runtime_error); // MIPS
}

// Built without Wine, those for Windows are as if they were not there. Otherwise all stays as above
static void withoutWine() {
    const std::string worker = getenv("LUVAR_WORKER");
    bridge::setEnvironment("LUVAR_WORKER", nullptr); // that would be used in place of Wine
    Store s((g_dir / "without-wine").string(), {});
    const std::string windows = file("foo_only.dll", dll(true)), all = (g_dir / "foo_all.fb2k-component").string();
    if (usesWindows()) CHECK(s.install(windows).kind == Kind::Wine64);
    else {
        CHECK_THROWS(s.install(windows), std::runtime_error);
        const Component c = s.install(all);
        CHECK(c.kind == Kind::Native && !c.both && s.list().size() == 1);
        fs::create_directories(g_dir / "without-wine/foo_only"); // of another build
        fs::copy_file(windows, g_dir / "without-wine/foo_only/foo_only.dll");
        CHECK(s.list().size() == 1);
    }
    bridge::setEnvironment("LUVAR_WORKER", worker.c_str());
}

// The first start of the native foo_navidrome where the one for Windows was used
static void takingOver() {
    const auto entries = [](const std::map<std::string, std::string>& all) {
        bridge::Writer w;
        w.u32(0x3143564C);
        w.u32(uint32_t(all.size()));
        for (auto& [name, value] : all) { w.str(name); w.blob({value.begin(), value.end()}); }
        return std::string(w.data.begin(), w.data.end());
    };
    const auto save = [](const fs::path& p, const std::string& data) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << data; };
    const auto load = [](const fs::path& p) { std::ifstream f(p, std::ios::binary); return std::string{std::istreambuf_iterator<char>(f), {}}; };
    const std::string own = "scfg_var.A1B2C3D4-1111-2222-AABB-CCDDEEFF";
    const fs::path settings = g_dir / "component-settings", prefix = g_dir / "prefix";
    CHECK(!takeOver("foo_navidrome", settings.string(), prefix.string()).any && !fs::exists(settings / "native.config")); // there is none
    fs::create_directories(prefix / "dosdevices");
    fs::create_directories(g_dir / "music");
    fs::create_directory_symlink("../../music", prefix / "dosdevices/m:");
    const std::string before = entries({{own + "0101", "https://music.example"}, {own + "0B02", "/srv=M:\\All\n/old=Q:\\x"}, {"sother.thing", "no"}, {"ifoo_navidrome.prefetch", std::string(8, '\1')}});
    save(settings / "settings", before);
    save(settings / "native.config", entries({{"ifoo_navidrome.prefetch", std::string(8, '\2')}, {"sanother", "stays"}}));
    CHECK(!takeOver("foo_other", settings.string(), prefix.string()).any);
    const auto taken = takeOver("foo_navidrome", settings.string(), prefix.string());
    CHECK(taken.any && taken.unclear == std::vector<std::string>{"/old=Q:\\x"});
    CHECK(load(settings / "native.config") == entries({{own + "0101", "https://music.example"}, {own + "0B02", "/srv=" + fs::canonical(g_dir / "music").string() + "/All\n/old=Q:\\x"},
                                                       {"ifoo_navidrome.prefetch", std::string(8, '\2')}, {"sanother", "stays"}}));
    CHECK(load(settings / "settings") == before && !fs::exists(settings / "native.config.new"));
    CHECK((fs::status(settings / "native.config").permissions() & fs::perms(0077)) == fs::perms::none);
    save(settings / "settings", before.substr(0, 40)); // damaged
    CHECK(!takeOver("foo_navidrome", settings.string(), prefix.string()).any);
}

static void chain() {
    const Component wide{"foo_wide", "/c/foo_wide.dll"}, narrow{"foo_narrow", "/c/foo_narrow.dll", Kind::Wine32};
    const auto offers = examine({wide, narrow});
    CHECK(offers.size() == 2 && offers[1].problem.empty() && offers[1].dsps.size() == 1 && offers[1].dsps[0].name == "Fake Z:\\c\\foo_narrow.dll");
    CHECK(offers[0].decoders.size() == 1 && offers[0].settings.size() == 4 && offers[0].settings[2] == (bridge::SettingsPage{"Media Library", "Fake"}) && offers[0].folder == "fake://" && offers[0].extensions == std::vector<std::string>{"fake"});
    const auto dsp = [&](size_t i) { return Dsp{offers[i].component, offers[i].dsps[0].guid, offers[i].dsps[0].name, true, offers[i].dsps[0].defaultPreset}; };
    const std::vector<bridge::Chunk> in{{44100, 2, 3, std::vector<double>(200, 0.8)}};
    // Each worker halves the level, whatever it holds: three in a row here, of either kind in turn
    Chain c({dsp(0), dsp(0), dsp(1), dsp(0)});
    const auto out = c.process(in);
    CHECK(out.chunks.size() == 1 && out.chunks[0].samples == std::vector<double>(200, 0.1) && out.latency == 0.375);
    c.reset();

    // Those that are off are passed by, here the second worker and one of ours
    auto off = dsp(1);
    off.off = true;
    const auto mono = builtIn("stereo-to-mono");
    Chain some({dsp(0), off, {builtIn().component, mono.guid, mono.name, false, {}, true}});
    CHECK(some.process(in).chunks[0].samples == std::vector<double>(200, 0.4));
    CHECK(Chain({off}, true).process(in).chunks[0].samples == in[0].samples);
    bridge::setEnvironment("LUVAR_FAKE_SWITCH", "1");
    std::atomic<int> switched{-1};
    Chain tells({dsp(0), dsp(1)}, false, [&](size_t n, bool now) { switched = int(n) * 10 + now; });
    std::thread its([&] { tells.configure(1); });
    while (switched < 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(switched == 11);
    tells.process(in);
    CHECK(tells.process(in).chunks[0].samples[0] == 0.4);
    its.join();
    bridge::setEnvironment("LUVAR_FAKE_SWITCH", nullptr);

    // The window of the last one, while audio plays; the fake one closes after two blocks
    bridge::Bytes preset;
    std::thread window([&] { preset = c.configure(3); });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    c.process(in);
    c.process(in);
    window.join();
    CHECK(preset == bridge::Bytes(20, 42));
    // One that stays open does not outlive the workers
    std::thread stuck([&] { CHECK_THROWS(c.configure(0), bridge::WorkerGone); });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    c.kill();
    stuck.join();

    // One that replaces another has its workers, but for those with a component that changed
    const auto swap = builtIn("swap-stereo");
    const Dsp ours{builtIn().component, swap.guid, swap.name, false, {}};
    auto quiet = dsp(0);
    quiet.off = true;
    auto one = std::make_unique<Chain>(std::vector{dsp(0), dsp(1)});
    auto two = std::make_unique<Chain>(std::vector{ours, dsp(0), dsp(1)}, false, nullptr, one.get());
    CHECK(two->find(*one, 0) == 1u && two->find(*one, 1) == 2u && !one->find(*two, 0));
    one.reset();
    CHECK(two->process(in).chunks[0].samples[0] == 0.2);
    auto three = std::make_unique<Chain>(std::vector{quiet, ours}, false, nullptr, two.get());
    CHECK(three->find(*two, 1) == 0u && !three->find(*two, 2) && three->process(in).chunks[0].samples == in[0].samples);
    two.reset();
    auto four = std::make_unique<Chain>(std::vector{dsp(0), ours}, false, nullptr, three.get(), std::set<std::string>{wide.path});
    CHECK(!four->find(*three, 0) && four->process(in).chunks[0].samples[0] == 0.4 && three->process(in).chunks[0].samples == in[0].samples);

    // Also with the same component in two of them, when another one changed
    const std::vector twice{dsp(0), ours, dsp(0)};
    const Chain apart(twice), again(twice, false, nullptr, &apart, std::set<std::string>{"/c/foo_other.dll"});
    CHECK(again.find(apart, 0) == 0u && again.find(apart, 2) == 2u);

    Chain strict({dsp(0)}, true);
    CHECK(strict.process(in).chunks[0].samples[0] == 0.4);
    bridge::setEnvironment("LUVAR_WORKER", (std::string(getenv("FAKE")) + " crash").c_str());
    Chain fails({dsp(0)}, true);
    fails.process(in);
    fails.process(in);
    CHECK_THROWS(fails.process(in), bridge::WorkerGone);
    bridge::setEnvironment("LUVAR_WORKER", (std::string(getenv("FAKE")) + " exit").c_str());
    const auto broken = examine({wide, narrow});
    CHECK(broken.size() == 2 && !broken[0].problem.empty() && !broken[1].problem.empty());
}

static void decoders() {
    const auto offers = examine({{"foo_input", "/c/foo_input.dll"}});
    bridge::setEnvironment("LUVAR_FAKE_COVER", file("cover", "a picture").c_str());
    Decoders d(offers);
    CHECK(d.handles("/music/a.FAKE") && !d.handles("/music/a.flac") && !d.handles("/music.fake/a") && d.extensions() == std::vector<std::string>{"fake"});
    const auto tracks = d.read(file("song.fake", "12345"));
    CHECK(tracks.size() == 3 && tracks[2].subsong() == 2 && tracks[2].length == 2.5 && tracks[0].size == 5);
    CHECK(tracks[1].values("artist") == (std::vector<std::string>{"A", "B1"}) && *tracks[0].information("codec") == "Fake");
    CHECK_THROWS(d.open({"/a.flac"}, false), audio::Error);
    CHECK(Decoders({}).extensions().empty());
    // Addresses that only a component knows. What it leaves to us is named after its address, as the real one may hold a key
    CHECK(d.handles("fake://x") && d.plays("fake://x") && !d.plays("other://x") && !d.handles("http://host/a.fake") && !Decoders({}).plays("fake://x"));
    CHECK_THROWS(d.open({"other://x"}, false), audio::Error);
    CHECK(d.read("fake://elsewhere/not/there.wav").size() == 1);
    try { d.open({"fake://elsewhere/not/there.wav"}, false); CHECK(false); }
    catch (const audio::Error& e) { CHECK(std::string(e.what()).find("/not/there") == std::string::npos); }
    CHECK_THROWS(d.open({"fake://elsewhereconcat:x"}, false), audio::Error);
    // Covers. What nobody waits for any more is answered later, which harms nobody
    const auto cover = [&](const char* address, const std::function<bool()>& unwanted = {}) { const auto b = d.artwork(address, unwanted); return std::string(b.begin(), b.end()); };
    CHECK(cover("fake://shelf/Artist/1.mp3") == "a picture" && cover("fake://shelf").empty() && cover("fake://broken").empty());
    CHECK(cover("other://x").empty() && cover("http://host/Artist/a.fake").empty() && cover("/Artist/a.fake").empty() && Decoders({}).artwork("fake://x/Artist/").empty());
    int asked = 0;
    CHECK(cover("fake://late/Artist/1", [&] { return ++asked == 3; }).empty() && asked == 3);
    CHECK(cover("fake://shelf/Artist/2.mp3") == "a picture" && d.read("fake://x").size() == 1);
    const auto listeners = examine({{"foo_fake", "/c/foo_fake.dll"}});
    CHECK(!offers[0].listens && listeners[0].listens);
    CHECK(offers[0].visuals.empty() && listeners[0].visuals.size() == 3 && listeners[0].visuals[0].panel && listeners[0].visuals[1].name == "Fake window");
    // One that listens has a single worker for all of that, also when the decoders are made again
    std::vector<std::shared_ptr<Host>> started;
    const auto start = [&](const Component& c) { started.push_back(std::make_shared<Host>(c)); return started.back(); };
    auto two = examine({{"other", "/c/other.dll"}, {"foo_fake", "/c/foo_fake.dll"}});
    CHECK(!two[0].listens && two[1].listens);
    two[0].extensions = {"else"};
    auto shared = std::make_unique<Decoders>(two, start);
    const auto isHost = [&](const Decoders& d, bool newest = false) { // in two steps: host() may add to started
        const auto host = d.host(two[1].component);
        return !started.empty() && host == (newest ? started.back() : started.front());
    };
    CHECK(isHost(*shared) && shared->artwork("fake://shelf/Artist/1.mp3").size() == 9);
    CHECK(shared->read(file("song.fake", "12345")).size() == 3 && started.size() == 1);
    auto next = std::make_unique<Decoders>(two, start, shared.get());
    shared.reset();
    CHECK(next->read(file("song.fake", "12345")).size() == 3 && isHost(*next) && started.size() == 1);
    CHECK_THROWS(next->host(two[0].component), audio::Error);
    next->renew(two[0].component.path);
    CHECK(isHost(*next));
    next->renew(two[1].component.path);
    CHECK(isHost(*next, true) && started.size() == 2);
    CHECK(next->read(file("song.fake", "12345")).size() == 3 && started.size() == 2);
    started[0].reset(); // nothing else holds on to the old one
    const auto gone = started.back()->pid();
    started.back()->kill(); // after a crash there is a new one for both
    CHECK(next->read(file("song.fake", "12345")).size() == 3 && started.size() >= 3 && isHost(*next, true) && started.back()->pid() != gone);
    const auto count = started.size();
    started.clear();
    next = std::make_unique<Decoders>(two, start); // none is started without need
    CHECK(next->handles("/a.fake") && started.empty() && count >= 3);
    CHECK(offers[0].viewers == std::vector<std::string>{"Fake library"});
}

// What a component does with tracks: it gets their sound from us, and says which tags are to be written
static void commands() {
    const auto offers = examine({{"foo_fake", "/c/foo_fake.dll"}, {"plain", "/c/plain.dll"}});
    CHECK(offers[0].commands.size() == 4 && offers[0].commands[3].group && offers[1].commands.empty());
    CHECK((offers[0].commands[0] == bridge::TrackCommand{"00000000000000000000000000000001", "Measure & write", "Writes down how long tracks are.", {"Fake tools"}, true}));
    struct Tone : audio::Source { // two seconds in all
        audio::TrackInfo info_;
        double at = 0, end;
        explicit Tone(const audio::Track& t) : at(t.start), end(t.end > 0 ? t.end : 2) { info_.format = {1000, 2, 3, 16, false}; info_.length = end - at; info_.canSeek = true; }
        const audio::TrackInfo& info() const override { return info_; }
        bool read(audio::Block& b) override {
            const auto frames = size_t(std::lround(std::min(0.1, end - at) * 1000));
            b = {info_.format, std::vector<double>(frames * 2, 0.5)};
            at += double(frames) / 1000;
            return frames > 0;
        }
        void seek(double) override {}
    };
    std::mutex mutex;
    std::vector<audio::Track> opened;
    std::vector<bridge::PlayerCommand> told;
    const auto given = std::make_shared<Given>();
    Host host(offers[0].component, [&](bridge::PlayerCommand c) { std::lock_guard l(mutex); told.push_back(std::move(c)); }, {}, {[&](const audio::Track& t) -> std::unique_ptr<audio::Source> {
        std::lock_guard l(mutex);
        opened.push_back(t);
        if (std::string(t.path).find("broken") != std::string::npos) throw audio::Error("cannot be read");
        return std::make_unique<Tone>(t);
    }, {}}, given);
    const auto track = [](const char* path, const char* sheet = "", double start = 0, double end = 0) {
        core::Track t;
        t.path = path; t.setSheet(sheet); t.setStart(start); t.setEnd(end);
        t.tags = {{"title", "T"}, {"comment", "gone"}};
        return std::make_shared<const core::Track>(t);
    };
    host.runCommand(offers[0].commands[0].id, {track("/m/a.flac"), track("/m/broken.flac"), track("/m/b.flac", "/m/b.cue", 0, 0.5), track("/m/b.flac", "/m/b.cue", 0.5, 2)});
    { // Of very many tracks the parts of files are all known to the end, as their numbers say nothing
        Given many;
        for (int i = 0; i < 2000; ++i) many.add(*track("/m/b.flac", "/m/b.cue", i, i + 1));
        for (int i = 0; i < 2000; ++i) many.add(*track(("/m/" + std::to_string(i) + ".flac").c_str()));
        const auto first = many.find("/m/b.cue", 1);
        CHECK(first && first->path == "/m/b.flac" && first->end() == 1 && many.find("/m/b.cue", 1999 * 75 + 1) && many.find("/m/1999.flac", 0) && !many.find("/m/0.flac", 0));
    }
    std::lock_guard l(mutex);
    CHECK(opened.size() == 4 && opened[0].path == "/m/a.flac" && opened[3].path == "/m/b.flac" && opened[3].start == 0.5 && opened[3].end == 2);
    CHECK(told.size() == 1 && told[0].kind == bridge::PlayerCommand::Tag && told[0].tracks.size() == 4);
    const auto& t = told[0].tracks;
    CHECK((t[0].path == "/m/a.flac" && t[0].tags == bridge::Fields{{"BPM", "20"}, {"GENRE", "A"}, {"Genre", "B"}, {"COMMENT", ""}}));
    CHECK((t[1].tags == bridge::Fields{{"PROBLEM", "cannot be read"}}));
    CHECK(t[2].path == "/m/b.cue" && t[2].tags[0].second == "5" && t[3].path == "/m/b.cue" && t[3].tags[0].second == "15");
    CHECK(given->find(t[3].path, t[3].subsong)->start() == 0.5 && given->find(t[2].path, t[2].subsong)->end() == 0.5 && !given->find("/m/c.flac", 0));
    // Covers, also of the one that plays, by what is known here
    std::vector<bridge::SourceAnswer> answers;
    std::condition_variable more;
    std::mutex m;
    core::Track now;
    now.path = "/m/now.flac";
    now.tags = {{"title", "Now"}};
    given->play(now);
    {
        Sources sources({{}, [](const core::Track& t, uint32_t which, const std::function<bool()>& unwanted) { CHECK(!unwanted()); const auto v = t.values("title"); const std::string s = (v.empty() ? "?" : v[0]) + std::to_string(which); return bridge::Bytes(s.begin(), s.end()); }}, given,
                        [&](const bridge::SourceAnswer& a) { std::lock_guard l(m); answers.push_back(a); more.notify_all(); });
        const auto ask = [&](const char* path, uint32_t which) {
            bridge::SourceQuestion q;
            q.number = which + 1; q.kind = bridge::SourceQuestion::Cover; q.path = path; q.source = which;
            std::unique_lock l(m);
            answers.clear();
            sources.ask(q);
            CHECK(more.wait_for(l, std::chrono::seconds(5), [&] { return !answers.empty(); }) && answers[0].number == which + 1 && answers[0].problem.empty());
            return std::string(answers[0].picture.begin(), answers[0].picture.end());
        };
        CHECK(ask("/m/now.flac", 0) == "Now0" && ask("/m/a.flac", 2) == "T2" && ask("/m/other.flac", 3) == "?3");
    }
    { // Files of any size have their own way, which is there from the first of them until the end
        int made = 0, ended = 0;
        std::vector<uint32_t> taken;
        Supply supply;
        supply.web = [](const bridge::SourceQuestion&, bridge::SourceAnswer& a, const std::function<bool()>&) { a.status = "whole"; };
        supply.parts = [&](std::function<void(const bridge::SourceAnswer&)> answer) {
            ++made;
            const std::shared_ptr<int> end(&ended, [](int* n) { ++*n; });
            return [&taken, answer, end](const bridge::SourceQuestion& q) {
                if (!q.parts && q.kind != bridge::SourceQuestion::More) return false;
                taken.push_back(q.number);
                bridge::SourceAnswer a;
                a.number = q.number;
                a.status = "parts";
                std::thread([&] { answer(a); }).join();
                return true;
            };
        };
        std::map<uint32_t, std::string> got;
        Sources sources(supply, given, [&](const bridge::SourceAnswer& a) { std::lock_guard l(m); got[a.number] = a.status; more.notify_all(); });
        const auto ask = [&](uint32_t number, uint32_t kind, bool parts) { bridge::SourceQuestion q; q.number = number; q.kind = kind; q.parts = parts; sources.ask(q); };
        ask(1, bridge::SourceQuestion::Web, false);
        CHECK(!made);
        ask(2, bridge::SourceQuestion::Web, true);
        ask(3, bridge::SourceQuestion::More, false);
        ask(4, bridge::SourceQuestion::Web, false);
        {
            std::unique_lock l(m);
            CHECK(more.wait_for(l, std::chrono::seconds(5), [&] { return got.size() == 4; }));
            CHECK(got[1] == "whole" && got[2] == "parts" && got[3] == "parts" && got[4] == "whole");
        }
        CHECK(made == 1 && taken == std::vector<uint32_t>({2, 3}) && !ended);
        sources.stop();
        ask(5, bridge::SourceQuestion::Web, true);
        CHECK(made == 1 && ended == 1 && taken.size() == 2);
    }
    CHECK_THROWS(host.runCommand(offers[0].commands[1].id, {}), bridge::WorkerError);
    CHECK_THROWS(host.runCommand(offers[0].commands[2].id, {}), bridge::WorkerGone);
}

int main(int argc, char** argv) {
    CHECK(argc == 3);
    bridge::setEnvironment("FAKE", argv[2]);
    bridge::setEnvironment("LUVAR_WORKER", (std::string(argv[2]) + " gain").c_str());
    char dir[] = "/tmp/luvar-components-XXXXXX";
    CHECK(mkdtemp(dir));
    g_dir = dir;
    bridge::setEnvironment("LUVAR_WINEPREFIX", (g_dir / "wine").c_str());
    const std::string t = argv[1];
    if (t == "archive") archive();
    else if (t == "store") { store(); nativeOnes(); withoutWine(); takingOver(); }
    else if (t == "chain") chain();
    else if (t == "decoders") decoders();
    else if (t == "commands") commands();
    else return 2;
    fs::remove_all(g_dir);
}
