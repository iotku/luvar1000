// Runs the real worker and a real component under Wine.
// usage: wine-test BUILD_DIR (worker/build/x64 or worker/build/Win32) [WRONG_ARCH_BUILD_DIR]
#include "bridge/chain_host.h"
#include "check.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <fcntl.h>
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

static void decoding(WorkerClient& c, const std::string& dll) {
    char dir[] = "/tmp/luvar-decode-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string root = dir;
    constexpr uint32_t kFrames = 50000;
    const std::string good = root + "/\u00dcbung \u97f3 #1?.lvt";
    const auto samples = writeTestFile(good, kFrames, 2);

    auto list = c.listInputs(dll);
    CHECK(list.inputs.size() == 2 && list.inputs[0].name != list.inputs[1].name);
    CHECK(list.masks == std::vector<std::string>{"*.LVT"});

    auto a = c.openInput(dll, toWinePath(good), 0);
    auto b = c.openInput(dll, toWinePath(good), 1); // both stay open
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
    CHECK_THROWS(c.openInput(dll, toWinePath(good), 2), WorkerError);

    CHECK_THROWS(c.openInput(dll, toWinePath(root + "/missing.lvt")), WorkerError);
    CHECK_THROWS(c.openInput(dll, toWinePath(root + "/other.xyz")), WorkerError);
    std::ofstream(root + "/mini.lvt") << "LVTR";
    try { c.openInput(dll, toWinePath(root + "/mini.lvt")); CHECK(!"opened without its shared file"); }
    catch (const WorkerError& e) { CHECK(e.what() == "fixture could not load (file not found: " + root + "/Shared.LVTLIB)"); }
    writeTestFile(root + "/shared.lvtlib", 10, 1); // names in such files often differ in case
    c.closeInput(c.openInput(dll, toWinePath(root + "/mini.lvt")).handle);
    writeTestFile(root + "/cut.lvt", kFrames, 1, 1000);
    auto t = c.openInput(dll, toWinePath(root + "/cut.lvt"));
    CHECK_THROWS(readAll(t.handle), WorkerError);
    CHECK(c.alive());

    // What a component leaves to the player
    CHECK(c.plays(dll, "fixture://x") && !c.plays(dll, "other://x"));
    const auto web = c.openInput(dll, toWinePath("fixture://web/x"));
    CHECK(web.elsewhere == "http://host/stream?id=1" && web.headers == "X-Key: abc\r\n" && web.length == 7 && has(web.tags, "title", "web/x"));
    const std::string unknown = root.substr(1) + "/\u00dcbung.xyz";
    CHECK(c.openInput(dll, "fixture://local/" + unknown).elsewhere == "http://host/plain"); // there is no such file
    std::ofstream("/" + unknown) << "something";
    CHECK(c.openInput(dll, "fixture://local/" + unknown).elsewhere == "/" + unknown);
    writeTestFile(root + "/plain.lvt", 10, 1); // which a component decodes itself
    const auto decoded = c.openInput(dll, "fixture://local/" + root.substr(1) + "/plain.lvt");
    CHECK(decoded.elsewhere.empty() && c.readInput(decoded.handle, 1)[0].frames() == 10);
    std::filesystem::remove_all(root);
}

// A page of preferences inside a window of the player: pictures come, and what the user does goes back
static void mirroring(const WorkerOptions& opt, const std::string& dll) {
    using I = PageInput;
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<uint32_t> shown;
    uint32_t width = 0, height = 0, pictures = 0;
    std::vector<PageChoices> choices;
    std::string copied;
    PageCallbacks calls;
    calls.picture = [&](PagePicture p) {
        std::lock_guard lock(mutex);
        if (p.width != width || p.height != height) { width = p.width; height = p.height; shown.assign(size_t(width) * height, 0); CHECK(p.w == width && p.h == height); }
        for (uint32_t y = 0; y < p.h; ++y) std::memcpy(&shown[size_t(p.y + y) * width + p.x], p.row(y), size_t(p.w) * 4);
        ++pictures;
        changed.notify_all();
    };
    calls.choices = [&](PageChoices c) { std::lock_guard lock(mutex); choices.push_back(std::move(c)); changed.notify_all(); };
    calls.copied = [&](std::string s) { std::lock_guard lock(mutex); copied = std::move(s); changed.notify_all(); };
    WorkerClient w(opt, {}, {}, calls);
    const auto pages = w.listSettings(dll);
    const uint32_t page = uint32_t(std::find(pages.begin(), pages.end(), SettingsPage{"Tools", "Fixture controls"}) - pages.begin());
    CHECK(page < pages.size());
    const auto wait = [&](auto done) { std::unique_lock lock(mutex); return changed.wait_for(lock, 20s, done); };
    const auto region = [&](uint32_t y) { std::vector<uint32_t> r; std::lock_guard lock(mutex); for (uint32_t row = y; row < y + 20; ++row) r.insert(r.end(), shown.begin() + long(row * width + 10), shown.begin() + long(row * width + 60)); return r; };
    const auto settled = [&] { for (uint32_t n = 0, last = UINT32_MAX; n < 40; ++n) { { std::lock_guard lock(mutex); if (pictures == last) return; last = pictures; } std::this_thread::sleep_for(300ms); } };
    const auto send = [&](uint32_t kind, int x, int y, uint32_t held = 0, int code = 0, const std::string& text = "") { I i; i.kind = kind; i.x = x; i.y = y; i.held = held; i.code = code; i.text = text; w.pageInput(i); };
    const auto click = [&](int x, int y) { send(I::Move, x, y); send(I::Press, x, y, I::Left, I::Left); send(I::Release, x, y, 0, I::Left); };
    const auto controls = [&] {
        for (auto& [name, value] : w.openInput(dll, toWinePath("/tmp/luvar-mirror.lvt")).tech) if (name == "controls") return value;
        return std::string();
    };
    writeTestFile("/tmp/luvar-mirror.lvt", 10, 1);

    const auto least = w.showPage(dll, page, 400, 250);
    CHECK(least.first >= 300 && least.first < 330 && least.second >= 200);
    CHECK(wait([&] { return width == 400 && height == 250; }));
    CHECK((shown[size_t(240) * 400 + 390] & 0xFFFFFF) == 0x0AC81E); // its own background, to the edge
    CHECK(std::system("test -z \"$(xdotool search --onlyvisible --name . 2>/dev/null)\"") == 0); // nothing on the desktop
    settled();
    const auto unchecked = region(10);
    click(20, 20);
    settled();
    CHECK(region(10) != unchecked);
    click(50, 50);
    send(I::Text, 0, 0, 0, 0, "h\xC3\xA4llox");
    send(I::KeyDown, 0, 0, 0, 0x08); // backspace
    send(I::KeyUp, 0, 0, 0, 0x08);
    click(50, 80);
    CHECK(wait([&] { return choices.size() == 1; }));
    CHECK(choices[0].names == (std::vector<std::string>{"One", "Two", "Three"}) && choices[0].current == 0 && choices[0].x == 10 && choices[0].page == page);
    for (size_t i = 2; i <= 60; ++i) { // right after a click elsewhere, which must not get this one too
        send(I::Choose, 0, 0, 0, -1);
        click(50, 50);
        std::this_thread::sleep_for(std::chrono::microseconds(i * 50));
        click(50, 80);
        if (!wait([&] { return choices.size() == i; })) std::fprintf(stderr, "lost click %zu\n", i);
        CHECK(choices.size() == i);
    }
    send(I::Choose, 0, 0, 0, 2);
    send(I::KeyDown, 0, 0, 0, 0x09); // tab, to the slider
    send(I::KeyUp, 0, 0, 0, 0x09);
    for (int i = 0; i < 3; ++i) { send(I::KeyDown, 0, 0, 0, 0x27); send(I::KeyUp, 0, 0, 0, 0x27); }
    settled();
    w.applyPages();
    if (controls() != "1|h\xC3\xA4llo|2|3|0") std::fprintf(stderr, "applied: %s\n", controls().c_str());
    CHECK(controls() == "1|h\xC3\xA4llo|2|3|0");
    // Dragging, which the control follows in a loop of its own
    send(I::Press, 20, 115, I::Left, I::Left);
    send(I::Release, 20, 115, 0, I::Left);
    settled();
    w.applyPages();
    CHECK(controls() == "1|h\xC3\xA4llo|2|0|0" || controls() == "1|h\xC3\xA4llo|2|1|0");
    // A click beside the thumb takes it there, where it can be dragged on. The wheel moves it, too, finely with Ctrl
    const auto sliders = [&] { settled(); w.applyPages(); int a = -1, b = -1; std::sscanf(controls().c_str(), "1|h\xC3\xA4llo|2|%d|%d", &a, &b); return std::pair{a, b}; };
    const auto near = [](int a, int b, int by) { return std::abs(a - b) <= by; };
    click(160, 115);
    const auto first = sliders();
    std::fprintf(stderr, "sliders: %d, %d\n", first.first, first.second);
    CHECK(near(first.first, 77, 3) && first.second == 0);
    send(I::Press, 60, 115, I::Left, I::Left);
    for (int x = 60; x <= 110; x += 5) send(I::Move, x, 115, I::Left);
    send(I::Release, 110, 115, 0, I::Left);
    CHECK(near(sliders().first, 50, 3));
    click(265, 150);
    const int low = sliders().second;
    CHECK(near(low, 7600, 500)); // from the top down
    send(I::Wheel, 265, 100, 0, 120);
    CHECK(sliders().second == low - 100);
    send(I::Wheel, 265, 100, 0, -240);
    CHECK(sliders().second == low + 100);
    send(I::Wheel, 265, 100, I::Control, -120);
    CHECK(sliders().second == low + 101);
    for (int i = 0; i < 3; ++i) send(I::Wheel, 265, 100, 0, 40); // a third of a notch each
    CHECK(sliders().second == low + 1);
    const int here = sliders().first;
    send(I::Wheel, 100, 115, 0, 120); // though the other has the focus
    CHECK(sliders() == std::pair(here + 1, low + 1));
    w.resetPage();
    // In the colours of the player, there and back
    const auto colour = [&](uint32_t x, uint32_t y) { std::lock_guard lock(mutex); return shown[size_t(y) * width + x] & 0xFFFFFF; };
    w.showPage(dll, uint32_t(pages.size()) - 1, 300, 200);
    CHECK(wait([&] { return width >= 300 && height >= 200 && width != 400; }));
    const auto use = [](bool dark) {
        const uint32_t list = dark ? 0x181818 : 0xFFFFF0, face = dark ? 0x202020 : 0xF0F0E0, text = dark ? 0xE0E0E0 : 0x101010;
        setColours({dark, {{5, list}, {8, text}, {15, face}, {18, text}, {20, face}, {22, face}, {16, text}, {21, text}, {17, text}}});
        return std::pair{list, face};
    };
    for (const bool dark : {true, false, true, false}) {
        const auto [list, face] = use(dark);
        CHECK(wait([&] { return (shown[size_t(150) * width + 100] & 0xFFFFFF) == list; }));
        settled();
        CHECK((colour(100, 3) == face) == dark); // the head of the list is a picture unless it is dark
    }
    { // A list that is made only after the colours have changed
        std::vector<uint32_t> late;
        uint32_t across = 0;
        PageCallbacks its;
        its.picture = [&](PagePicture p) {
            std::lock_guard lock(mutex);
            if (p.w == p.width && p.h == p.height) { late.assign(size_t(p.w) * p.h, 0); across = p.w; }
            for (uint32_t y = 0; y < p.h && late.size() == size_t(p.width) * p.height; ++y) std::memcpy(&late[size_t(p.y + y) * p.width + p.x], p.row(y), size_t(p.w) * 4);
            changed.notify_all();
        };
        WorkerClient other(opt, {}, {}, its);
        other.listSettings(dll);
        const uint32_t list = use(true).first;
        other.showPage(dll, uint32_t(pages.size()) - 1, 300, 200);
        CHECK(wait([&] { return across && (late[size_t(150) * across + 100] & 0xFFFFFF) == list; }));
        use(false);
    }
    // Other pages, and back: what was typed is still there
    w.showPage(dll, 0, 200, 100);
    w.showPage(dll, page, 100, 100);
    CHECK(wait([&] { return width == least.first; }));
    click(50, 50);
    send(I::KeyDown, 0, 0, I::Control, 'A');
    send(I::KeyUp, 0, 0, I::Control, 'A');
    send(I::KeyDown, 0, 0, 0, 0x23); // to the end, and back while selecting
    send(I::KeyDown, 0, 0, I::Shift, 0x24);
    settled();
    send(I::KeyDown, 0, 0, I::Control, 'C');
    CHECK(wait([&] { return !copied.empty(); }));
    CHECK(copied == "reset");
    std::filesystem::remove("/tmp/luvar-mirror.lvt");
}

// The same for a video: one picture for each step of its clock, whatever time that takes, with the sound of just then
static void filming(const WorkerOptions& opt, const std::string& dll) {
    const auto all = [&] { WorkerClient w(opt); return w.listVisuals(dll); }();
    struct Film { int kind; const char* name; uint32_t rate = 60, ahead = 4; };
    // Those of Direct3D 11 come late: also when they do not draw each time, and when nothing more is asked for until one is there
    const Film films[] = {{0, "Fixture GDI"}, {0, "Fixture GDI", 120}, {1, "Fixture Direct2D"}, {2, "Fixture Direct3D 11"}, {2, "Fixture Direct3D 11", 120, 6}, {2, "Fixture Direct3D 11", 120, 1},
                          {3, "Fixture Direct3D 9"}, {4, "Fixture OpenGL"}, {5, "Fixture Vulkan"}, {7, "Fixture DirectDraw"}};
    for (const auto& [kind, name, rate, ahead] : films) {
        if (kind && std::getenv("LUVAR_ONLY_GDI")) continue;
        constexpr uint32_t kPictures = 240, kStage = 60;
        constexpr int kSize = 320 * 200;
        struct Seen { uint32_t number; bool fresh; int red, green, blue; };
        std::mutex mutex;
        std::condition_variable changed;
        std::vector<Seen> seen;
        std::atomic<int> live{0};
        PageCallbacks calls;
        calls.picture = [&](PagePicture p) { if (p.width == 160) ++live; };
        calls.film = [&](FilmPicture p) {
            Seen s{p.number, p.data() != nullptr, 0, 0, 0};
            if (s.fresh) {
                CHECK(p.width == 320 && p.height == 200);
                const auto at = [&](size_t i) { uint32_t v; std::memcpy(&v, p.data() + i * 4, 4); return v & 0xFFFFFF; };
                CHECK(at(0) == at(kSize - 1) && at(0) == at(kSize / 2));
                s.red = int(at(0) >> 16); s.green = int(at(0) >> 8 & 255); s.blue = int(at(0) & 255);
            }
            std::lock_guard lock(mutex);
            seen.push_back(s);
            changed.notify_all();
        };
        WorkerClient w(opt, {}, {}, calls);
        w.film();
        const auto id = std::find_if(all.begin(), all.end(), [&](auto& v) { return v.name == name; });
        CHECK(id != all.end());
        // First it is a panel as any other, which the user sets up, and of another size
        w.showPanel(dll, id->id, {}, 160, 100);
        for (int i = 0; i < 1200 && live < 5; ++i) {
            PageInput drawn;
            drawn.kind = PageInput::Drawn;
            w.pageInput(drawn);
            w.sound({100 + i * 0.05, true, 100 + i * 0.05, {{48000, 2, 3, std::vector<double>(4800, i % 2 ? 0.6 : 0.3)}}});
            std::this_thread::sleep_for(50ms);
        }
        CHECK(live >= 5);
        w.filmFrom(rate, 320, 200);
        const auto loud = [](uint32_t picture) { return picture / kStage % 2 ? 0.75 : 0.25; };
        std::chrono::steady_clock::time_point begun;
        double sent = 0;
        for (uint32_t n = 0; n < kPictures; ++n) {
            SoundData s{double(n) / rate, true, sent, {}};
            for (; sent < s.now + 0.2; sent += 1.0 / rate) s.chunks.push_back({48000, 2, 3, std::vector<double>(48000 / rate * 2, loud(uint32_t(std::lround(sent * rate))))});
            w.filmStep(n + 1, s);
            std::unique_lock lock(mutex);
            CHECK(changed.wait_for(lock, 60s, [&] { return seen.size() + ahead > n; }));
            if (n == ahead) begun = std::chrono::steady_clock::now();
        }
        { std::unique_lock lock(mutex); CHECK(changed.wait_for(lock, 30s, [&] { return seen.size() == kPictures; })); }
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - begun).count();
        const int green = 40 + kind % 6 * 40;
        int fresh = 0, turns = 0, wrong = 0;
        for (uint32_t n = 0; n < kPictures; ++n) {
            CHECK(seen[n].number == n + 1);
            if (!seen[n].fresh) seen[n] = {n + 1, false, n ? seen[n - 1].red : 0, n ? seen[n - 1].green : 0, n ? seen[n - 1].blue : 0};
            else ++fresh;
            if (n && seen[n].red != seen[n - 1].red) ++turns;
            if (n >= kStage && n % kStage > 8 && (std::abs(seen[n].green - green) > 2 || std::abs(seen[n].blue - loud(n) * 255) > 4)) ++wrong;
        }
        std::fprintf(stderr, "film of %s, %u a second: %d of %u pictures are new, %d differ from the last, %d are wrong, %.1f times as fast as it plays\n", name, rate, fresh, kPictures, turns, wrong, (kPictures - ahead) / double(rate) / took);
        CHECK(!wrong && turns >= int(kPictures) * (rate > 60 ? 45 : 95) / 100);
    }
}

// Visualisations, drawn in several ways, inside a window of the player
static void visualising(const WorkerOptions& opt, const std::string& dll) {
    setScreen({49152, 32768}); // the right one of two, if there are
    using I = PageInput;
    const auto all = [&] { WorkerClient w(opt); return w.listVisuals(dll); }();
    const auto named = [&](const std::string& name) { const auto i = std::find_if(all.begin(), all.end(), [&](auto& v) { return v.name == name; }); CHECK(i != all.end()); return *i; };
    CHECK(all.size() == 11 && named("Fixture GDI").panel && named("Fixture GDI").visual && !named("Fixture window").panel && named("Fixture facts").panel && !named("Fixture facts").visual);
    int kind = -1;
    std::vector<std::string> failed;
    const char* const finished = "/tmp/luvar-finished.txt";
    std::remove(finished);
    setenv("LUVAR_FIXTURE_END", "Z:\\tmp\\luvar-finished.txt", 1);
    for (const char* name : {"Fixture GDI", "Fixture Direct2D", "Fixture Direct3D 11", "Fixture Direct3D 9", "Fixture OpenGL", "Fixture Vulkan", "Fixture facts", "Fixture DirectDraw"}) {
        if (++kind && kind != 6 && std::getenv("LUVAR_ONLY_GDI")) { std::fprintf(stderr, "%s: skipped, as LUVAR_ONLY_GDI is set\n", name); continue; } // where Wine finds no graphics driver
        std::mutex mutex;
        std::condition_variable changed;
        std::vector<uint32_t> shown;
        uint32_t width = 0, height = 0, pictures = 0, through = 0; // through: shared memory
        std::vector<PageMenu> menus;
        Bytes kept;
        PageCallbacks calls;
        calls.picture = [&](PagePicture p) {
            std::lock_guard lock(mutex);
            if (p.width != width || p.height != height) { width = p.width; height = p.height; shown.assign(size_t(width) * height, 0); CHECK(p.w == width && p.h == height); }
            for (uint32_t y = 0; y < p.h; ++y) std::memcpy(&shown[size_t(p.y + y) * width + p.x], p.row(y), size_t(p.w) * 4);
            ++pictures;
            through += p.there != nullptr;
            changed.notify_all();
        };
        calls.menu = [&](PageMenu m) { std::lock_guard lock(mutex); menus.push_back(std::move(m)); changed.notify_all(); };
        calls.changed = [&](Bytes b) { std::lock_guard lock(mutex); kept = std::move(b); changed.notify_all(); };
        const auto wait = [&](auto done, std::chrono::milliseconds limit = 15s) { std::unique_lock lock(mutex); return changed.wait_for(lock, limit, done); };
        WorkerClient w(opt, {}, {}, calls);
        const auto send = [&](uint32_t what, int x = 0, int y = 0, uint32_t held = 0, int code = 0) { I i; i.kind = what; i.x = x; i.y = y; i.held = held; i.code = code; w.pageInput(i); };
        // The player's part: sound of a steady loudness, and a word for each picture
        std::atomic<bool> over{false}, draws{true};
        std::atomic<double> loud{0.5};
        std::thread player([&] {
            const auto begun = std::chrono::steady_clock::now();
            double sent = 0;
            uint32_t seen = 0;
            while (!over) {
                const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - begun).count(), until = now + 0.2;
                const size_t frames = size_t((until - sent) * 48000);
                w.sound({now, true, sent, {{48000, 2, 3, std::vector<double>(frames * 2, loud)}}});
                sent += double(frames) / 48000;
                bool more = false;
                { std::lock_guard lock(mutex); if (draws && pictures != seen) { seen = pictures; more = true; } }
                if (more) send(I::Drawn);
                std::this_thread::sleep_for(16ms);
            }
        });
        const auto least = w.showPanel(dll, named(name).id, {}, 320, 200);
        CHECK(least == std::pair(60u, 40u));
        const auto is = [&](int green, int blue) { // everywhere
            return !shown.empty() && [&](auto... at) { return ((std::abs(int(at >> 8 & 255) - green) < 3 && std::abs(int(at & 255) - blue) < 4) && ...); }(shown[0], shown[width - 1], shown[shown.size() / 2], shown[shown.size() - 1]);
        };
        const int green = 40 + kind % 6 * 40;
        const bool drawn = wait([&] { return is(green, 128); }, kind == 6 ? 45s : 15s); // that one compiles a shader first that would never be done
        uint32_t before, after;
        { std::lock_guard lock(mutex); before = pictures; }
        std::this_thread::sleep_for(1s);
        { std::lock_guard lock(mutex); after = pictures; }
        bool resized = false, louder = false;
        if (drawn) {
            loud = 0.25;
            louder = wait([&] { return is(green, 64); });
            send(I::Size, 500, 90);
            resized = wait([&] { return width == 500 && height == 90 && is(green, 64); });
        }
        bool back = false, shared = false;
        if (resized) { // nobody looks, first without a word, as with a window that is minimised, then with one. After each it is up to date
            draws = false;
            std::this_thread::sleep_for(700ms);
            loud = 0.5;
            draws = true;
            send(I::Drawn);
            back = wait([&] { return is(green, 128); });
            send(I::Hide);
            std::this_thread::sleep_for(300ms);
            loud = 0.25;
            send(I::Drawn);
            back = wait([&] { return is(green, 64); }) && back;
            std::lock_guard lock(mutex);
            shared = through == pictures;
        }
        std::fprintf(stderr, "%s: %s, %u pictures a second, louder %d, resized %d, back %d, all through shared memory %d, first pixel %06x\n", name, drawn ? "drawn" : "NOT DRAWN", after - before, louder, resized, back, shared, shown.empty() ? 0 : shown[0]);
        if (!drawn || !louder || !resized || !back || !shared) failed.push_back(name);
        if (kind == 0) {
            CHECK(after - before > 20);
            // Nobody draws them any more, so no more come
            draws = false;
            std::this_thread::sleep_for(300ms);
            { std::lock_guard lock(mutex); before = pictures; }
            std::this_thread::sleep_for(500ms);
            { std::lock_guard lock(mutex); CHECK(pictures == before); }
            draws = true;
            send(I::Drawn);
            const auto ask = [&] { send(I::Press, 30, 20, I::Right, I::Right); send(I::Release, 30, 20, 0, I::Right); };
            ask();
            CHECK(wait([&] { return menus.size() == 1; }));
            CHECK(menus[0].x == 30 && menus[0].y == 20 && menus[0].entries.size() == 4 && menus[0].entries[0].text == "&Moving" && menus[0].entries[0].flags == MenuEntry::Checked);
            CHECK(menus[0].entries[1].flags == MenuEntry::Separator && menus[0].entries[2].entries.size() == 2 && menus[0].entries[2].entries[1].text == "Bright" && menus[0].entries[3].flags == MenuEntry::Off);
            { std::lock_guard lock(mutex); before = pictures; }
            CHECK(wait([&] { return pictures > before + 5; })); // it goes on meanwhile
            send(I::Choose, 0, 0, 0, -1);
            ask();
            CHECK(wait([&] { return menus.size() == 2; }) && kept.size() <= 1 && menus[1].x == 30 && menus[1].y == 20); // it asked where the mouse is
            send(I::Choose, 0, 0, 0, 4);
            CHECK(wait([&] { return kept == Bytes{200}; }));
            CHECK(wait([&] { return (shown[0] >> 16 & 255) == 200; }));
            ask();
            CHECK(wait([&] { return menus.size() == 3; }) && menus[2].entries[2].entries[1].flags == MenuEntry::Checked);
            send(I::Choose, 0, 0, 0, -1);
            // Scroll Lock goes on and off, and does not mind that it repeats while it is held
            for (const bool on : {true, false, true}) {
                for (int i = 0; i < 4; ++i) send(I::KeyDown, 0, 0, 0, 0x91);
                send(I::KeyUp, 0, 0, 0, 0x91);
                const size_t had = menus.size();
                ask();
                CHECK(wait([&] { return menus.size() == had + 1; }) && bool(menus[had].entries[3].flags & MenuEntry::Checked) == on);
                send(I::Choose, 0, 0, 0, -1);
            }
            CHECK_THROWS(w.showPanel(dll, named(name).id, {}, 100, 100), WorkerError);
            CHECK(std::system("test -z \"$(xdotool search --onlyvisible --name . 2>/dev/null)\"") == 0); // nothing on the desktop
        }
        if (kind == 7 && drawn) { // whose window belongs to another thread
            send(I::Press, 30, 20, I::Right, I::Right);
            send(I::Release, 30, 20, 0, I::Right);
            CHECK(wait([&] { return menus.size() == 1; }) && menus[0].x == 30 && menus[0].y == 20 && menus[0].entries.size() == 4);
            { std::lock_guard lock(mutex); before = pictures; }
            CHECK(wait([&] { return pictures > before + 5; }));
            send(I::Choose, 0, 0, 0, 4);
            CHECK(wait([&] { return kept == Bytes{200} && (shown[0] >> 16 & 255) == 200; }));
            send(I::KeyDown, 0, 0, 0, 0x20);
            send(I::KeyUp, 0, 0, 0, 0x20);
            CHECK(wait([&] { return (shown[0] >> 16 & 255) == 50; }));
            send(I::KeyDown, 0, 0, 0, 0x0d);
            send(I::KeyUp, 0, 0, 0, 0x0d);
            CHECK(wait([&] { return (shown[0] >> 16 & 255) == 60; })); // full screen: heard of its new size, but not half way
        }
        over = true;
        player.join();
    }
    for (auto& f : failed) std::fprintf(stderr, "not shown: %s\n", f.c_str());
    CHECK(failed.empty());
    unsetenv("LUVAR_FIXTURE_END");
    CHECK(std::filesystem::file_size(finished) == 8); // what it did in the background was not cut off as its worker ended
    std::remove(finished);
    const char* const front = "/tmp/luvar-front.txt";
    std::remove(front);
    setenv("LUVAR_FIXTURE_FRONT", "Z:\\tmp\\luvar-front.txt", 1);
    setScreen({49152, 32768, true}); // the player is being used, so windows are kept above it
    WorkerClient w(opt);
    unsetenv("LUVAR_FIXTURE_FRONT");
    CHECK_THROWS(w.showPanel(dll, named("Fixture window").id, {}, 100, 100), WorkerError);
    std::thread window([&] { w.openVisual(dll, named("Fixture window").id); });
    for (int i = 0; i < 50; ++i) try { w.raiseWindow(); break; } catch (const WorkerError&) { std::this_thread::sleep_for(100ms); }
    for (int i = 0; i < 100 && !std::filesystem::exists(front); ++i) std::this_thread::sleep_for(100ms);
    CHECK(std::filesystem::exists(front)); // also that of another thread
    std::remove(front);
    w.closeWindow();
    window.join();
    setScreen({49152, 32768});
}

// One that stands still is told on the console, with what MilkDrop had opened and where it is
static void standingStill(const WorkerOptions& opt, const std::string& dll) {
    using I = PageInput;
    std::vector<const char*> names{"Fixture GDI"}; // on the main thread; the other has one of its own
    if (!std::getenv("LUVAR_ONLY_GDI")) names.push_back("Fixture DirectDraw");
    for (const char* name : names) {
        const std::string log = "/tmp/luvar-still.txt";
        const int real = dup(2), file = open(log.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
        CHECK(real >= 0 && file >= 0);
        dup2(file, 2); // the worker's, too
        std::string said;
        {
            std::atomic<unsigned> pictures{0};
            PageCallbacks calls;
            calls.picture = [&](PagePicture) { ++pictures; };
            WorkerClient w(opt, {}, {}, calls);
            std::string id;
            for (auto& v : w.listVisuals(dll)) if (v.name == name) id = v.id;
            w.showPanel(dll, id, {}, 160, 100);
            const auto begun = std::chrono::steady_clock::now();
            const auto send = [&](uint32_t what, int code = 0) { I i; i.kind = what; i.code = code; w.pageInput(i); };
            bool asked = false;
            double sent = 0;
            for (unsigned seen = 0; said.find("goes on") == said.npos;) {
                const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - begun).count();
                if (now > 25) break;
                const auto frames = size_t((now + 0.2 - sent) * 48000);
                w.sound({now, true, sent, {{48000, 2, 3, std::vector<double>(frames * 2, 0.5)}}});
                sent += double(frames) / 48000;
                if (const unsigned n = pictures; n != seen) { seen = n; send(I::Drawn); }
                if (!asked && now > 3 && pictures > 40) { asked = true; send(I::KeyDown, 0x13); }
                std::this_thread::sleep_for(16ms);
                std::ifstream in(log);
                said.assign(std::istreambuf_iterator<char>(in), {});
            }
        }
        dup2(real, 2);
        close(real);
        close(file);
        std::fprintf(stderr, "%s stands still:\n%s", name, said.c_str());
        const auto says = [&](const char* what) { return said.find(what) != said.npos; };
        CHECK(says("a visualisation stands still at the preset Z:\\tmp\\stands still.milk") && says("its main thread") && says("goes on, after"));
        CHECK(sizeof(void*) != 8 || opt.command.back().find("64") == std::string::npos || says("foo_dsp_fixture.dll+"));
        CHECK(!says("it still does"));
        std::remove(log.c_str());
    }
}

// A panel that shows what is selected, and has fields to type in. We are the player.
static void selecting(const WorkerOptions& opt, const std::string& dll) {
    using I = PageInput;
    std::mutex mutex;
    std::condition_variable changed;
    std::string heard;
    std::vector<bool> typing;
    int asked = 0;
    std::vector<PageChoices> choices;
    PageCallbacks calls;
    calls.picture = [](PagePicture) {};
    calls.choices = [&](PageChoices c) { std::lock_guard lock(mutex); choices.push_back(std::move(c)); changed.notify_all(); };
    calls.changed = [&](Bytes b) { std::lock_guard lock(mutex); heard.assign(b.begin(), b.end()); changed.notify_all(); };
    calls.typing = [&](bool on) { std::lock_guard lock(mutex); typing.push_back(on); changed.notify_all(); };
    WorkerClient w(opt, {}, [&](PlayerCommand c) { std::lock_guard lock(mutex); if (c.kind == PlayerCommand::Selection) ++asked; changed.notify_all(); }, calls);
    const auto wait = [&](auto done) { std::unique_lock lock(mutex); return changed.wait_for(lock, 15s, done); };
    const auto send = [&](uint32_t what, int x = 0, int y = 0, uint32_t held = 0, int code = 0) { I i; i.kind = what; i.x = x; i.y = y; i.held = held; i.code = code; w.pageInput(i); };
    std::string id, expected;
    for (auto& v : w.listVisuals(dll)) if (v.name == "Fixture fields") id = v.id;
    w.showPanel(dll, id, {}, 200, 200);
    CHECK(wait([&] { return asked == 1; }));
    // It says in its settings what it heard, and these are looked at every two seconds
    const auto hears = [&](const std::string& more) {
        expected += more;
        if (wait([&] { return heard.size() >= expected.size(); }) && heard == expected) return;
        std::cerr << "heard:\n" << heard << "expected:\n" << expected;
        CHECK(heard == expected);
    };
    const auto track = [](const char* path, const char* title) { TrackData t; t.path = path; t.known = true; t.length = 5; t.tags = {{"title", title}}; return t; };
    PlayerState s;
    s.number = 1;
    s.active = 1;
    s.lists = {{1, "First", 200000, true, false, {}}, {2, "Second", 1, true, false, {}}};
    s.chooses = true;
    s.chosen = {{1, track("Z:\\music\\a.flac", "One")}, {3, track("Z:\\music\\b.flac", "Two")}};
    w.setPlayer(s);
    hears("switch\nlist 2 One,Two\nselected One,Two\n");
    for (auto& l : s.lists) l.changed = false;
    ++s.number;
    w.setPlayer(s); // the same once more
    ++s.number;
    s.chooses = false;
    s.chosen.clear();
    s.position = 3;
    w.setPlayer(s); // and something else
    ++s.number;
    s.chooses = true;
    s.chosen = {{1, track("Z:\\music\\a.flac", "Uno")}};
    w.setPlayer(s);
    hears("tags Uno\nlist 1 Uno\nselected Uno\n");
    ++s.number;
    s.chosen = {{1, track("Z:\\music\\a.flac", "Eins")}};
    w.setPlayer(s); // the same track with other tags
    hears("tags Eins\n");
    ++s.number;
    s.chosen.clear();
    s.on = true;
    s.started = 1;
    s.track = track("Z:\\music\\c.flac", "Three");
    w.setPlayer(s);
    hears("list 0 \nplayed Three\n");
    ++s.number;
    s.active = 2;
    s.chooses = false;
    w.setPlayer(s);
    hears("switch\nlist 0 \nplayed Three\n");

    typing.clear();
    const auto click = [&](int y) { send(I::Press, 50, y, I::Left, I::Left); send(I::Release, 50, y, 0, I::Left); };
    click(10); // the field of Windows, the component's own, and a button
    CHECK(wait([&] { return typing.size() == 1 && typing[0]; }));
    click(50);
    CHECK(wait([&] { return typing.size() == 2 && !typing[1]; }));
    click(30);
    CHECK(wait([&] { return typing.size() == 3 && typing[2]; }));

    // A drop-down list of the component's own kind, which has room for two entries
    for (const auto& [n, told] : {std::pair{1, "entry 1\nclosed\n"}, {4, "entry 4\nclosed\n"}, {-1, "closed\n"}, {0, "entry 0\nclosed\n"}}) {
        choices.clear();
        click(70);
        CHECK(wait([&] { return !choices.empty(); }));
        CHECK(choices[0].names == (std::vector<std::string>{"Clear", "Restore", "Copy", "Paste", "Last"}) && choices[0].x == 50 && choices[0].y == 80);
        std::this_thread::sleep_for(200ms); // it is not told of again
        CHECK(choices.size() == 1);
        send(I::Choose, 0, 0, 0, n);
        hears(told);
    }
}

// DSPs that are off, whether by the player or by a box in a component's window
// A command on tracks: their sound comes from here, and the tags that are changed come back
static void onTracks(const WorkerOptions& opt, const std::string& dll) {
    std::mutex mutex;
    std::vector<PlayerCommand> told;
    std::map<uint32_t, int> left; // of what is open, in blocks of 0.1 s
    int asked = 0;
    bool wrong = false;
    WorkerClient* worker = nullptr;
    TagResult answer = TagResult::Written;
    WorkerClient w(opt, {}, [&](PlayerCommand c) {
        std::lock_guard l(mutex);
        if (c.kind == PlayerCommand::Tag) worker->answerTags(c.index, answer);
        told.push_back(std::move(c));
    }, {}, {}, [&](SourceQuestion q) {
        ++asked;
        if (q.kind == SourceQuestion::Close) { left.erase(q.source); return; }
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
        } else if (q.kind == SourceQuestion::Cover) { if (q.source == SourceQuestion::Front && q.path == "/music/a.flac") a.picture = Bytes(77, 1); }
        else if (q.kind == SourceQuestion::Seek) left[q.source] = 30 - int(q.seconds * 10);
        else for (double s = 0; s < q.seconds && left[q.source] > 0; s += 0.1) { --left[q.source]; a.chunks.push_back({44100, 2, 3, std::vector<double>(8820, 0.25)}); }
        worker->answer(a);
    });
    worker = &w;
    auto all = w.listCommands(dll);
    std::stable_partition(all.begin(), all.end(), [](auto& c) { return !c.group; }); // the order is that of the component's parts
    CHECK(all.size() == 4 && !all[0].group && !all[1].group && all[2].group && all[3].group && all[2].name == "Choose" && all[0].name == "Measure" && all[0].about == "Measures tracks." && all[0].menu == std::vector<std::string>{"Fixture tools"} && all[0].usual && !all[1].usual);
    std::vector<TrackData> tracks(4);
    tracks[0].path = toWinePath("/music/a.flac"); tracks[1].path = toWinePath("/music/broken.flac"); tracks[2].path = "http://host/b"; tracks[3].path = "server://song/1.mp3";
    for (auto& t : tracks) { t.known = true; t.length = 3; t.tags = {{"TITLE", "T"}, {"ARTIST", "First"}, {"COMMENT", "x"}}; }
    for (int again = 0; again < 2; ++again) {
        told.clear();
        const auto t = Clock::now();
        w.runCommand(dll, all[0].id, tracks);
        CHECK(Clock::now() - t < 20s);
        std::lock_guard l(mutex);
        CHECK(told.size() == 1 && told[0].kind == PlayerCommand::Tag && told[0].tracks.size() == 4 && !wrong && left.empty());
        const auto tag = [&](size_t i, const char* name) { std::string out; for (auto& [n, v] : told[0].tracks[i].tags) if (!strcasecmp(n.c_str(), name)) out += v + ";"; return out; };
        CHECK(told[0].tracks[0].path == "/music/a.flac" && told[0].tracks[1].path == "/music/broken.flac" && told[0].tracks[2].path == "http://host/b" && told[0].tracks[3].path == "server://song/1.mp3");
        const std::string page = "GET page X-Key: abc\r\n|", missing = "404 Not Found|";
        CHECK(tag(0, "asked") == page + page + missing + "GET missing |" + missing + "nobody there|POST form Content-Type: application/x-www-form-urlencoded\r\na%20b=1%262&c=~|200 OK|text/plain|6|POST json Content-Type: application/json\r\n{}|;");
        CHECK(tag(0, "measured") == "2.0 of 3.0 at 0.25, 77 bytes, none;" && tag(1, "measured") == "cannot be read;" && tag(2, "measured") == "3.0 of 3.0 at 0.25, none, none;" && tag(3, "measured") == tag(2, "measured"));
        CHECK(tag(0, "artist") == "First;Second;" && tag(0, "title").empty() && tag(0, "comment") == ";" && tag(0, "replaygain_track_gain") == "-6.50 dB;");
    }
    CHECK(asked > 10);
    // The user may refuse, of which the component hears
    const auto refused = [&](const TrackCommand& c, const MenuWay& way) {
        { std::lock_guard l(mutex); told.clear(); answer = TagResult::Refused; }
        w.runCommand(dll, c.id, tracks, way);
        std::lock_guard l(mutex);
        answer = TagResult::Written;
        return told.size() == 2 && told[0].kind == PlayerCommand::Tag && told[1].kind == PlayerCommand::Stop;
    };
    CHECK(refused(all[0], {}));
    CHECK_THROWS(w.runCommand(dll, all[1].id, tracks), WorkerError);
    CHECK_THROWS(w.runCommand(dll, std::string(32, '0'), tracks), WorkerError);

    // Menus that are made for the tracks
    CHECK(w.listEntries(dll, all[2].id, tracks).empty()); // not for so many
    tracks.resize(2);
    const auto chosen = [&](const TrackCommand& c, const MenuWay& way) {
        { std::lock_guard l(mutex); told.clear(); }
        w.runCommand(dll, c.id, tracks, way);
        std::lock_guard l(mutex);
        CHECK(told.size() == 1 && told[0].tracks.size() == 2 && told[0].tracks[1].tags.size() == 1);
        return told[0].tracks[1].tags[0].second;
    };
    const auto text = [](const auto& self, const std::vector<MenuEntry>& list) -> std::string { std::string s; for (auto& e : list) { s += e.text + std::to_string(e.flags); if (!e.entries.empty()) s += "(" + self(self, e.entries) + ")"; s += ","; } return s; };
    const std::string rest = "16,A & B10,4,Not now1,More0(2 tracks2,),None1,"; // Hidden, Checked | Radio, Separator, Off
    CHECK(text(text, w.listEntries(dll, all[2].id, tracks)) == rest);
    CHECK(text(text, w.listEntries(dll, all[2].id, tracks)) == "Now and then0," + rest);
    for (int again = 0; again < 2; ++again) CHECK(chosen(all[2], {{1, "A & B"}}) == "A & B" && chosen(all[2], {{4, "More"}, {0, "2 tracks"}}) == "2 tracks"); // also where it is not any more
    CHECK(refused(all[2], {{4, "More"}, {0, "2 tracks"}}));
    for (const MenuWay& way : {MenuWay{}, MenuWay{{0, "Gone"}}, MenuWay{{3, "Not now"}}, MenuWay{{4, "More"}}, MenuWay{{9, "Not seen"}}}) CHECK_THROWS(w.runCommand(dll, all[2].id, tracks, way), WorkerError);
    CHECK(text(text, w.listEntries(dll, all[3].id, tracks)) == std::string("Careless0,")); // no menu after all
    CHECK(chosen(all[3], {{0, "Careless"}}) == "Careless");
}

// What it has in the menus of the window
static void inMenus(const WorkerOptions& opt, const std::string& dll) {
    WorkerClient w(opt);
    auto all = w.listMain(dll);
    CHECK(all.size() == 3); // the settings of a DSP and visualisations are elsewhere
    CHECK(all[0].name == "Fixture toggle" && all[0].text == "Turn it on" && all[0].about == "Turns something on and off" && all[0].flags == 0);
    CHECK((all[0].menu == std::vector<std::string>{"Playback", "Fixture tools"}));
    CHECK(all[1].flags == MenuEntry::Hidden && all[2].flags == 0 && all[2].text == "Fixture later");
    CHECK_THROWS(w.runMain(dll, all[2].id), WorkerError);
    CHECK_THROWS(w.runMain(dll, std::string(32, '0')), WorkerError);
    const auto now = w.runMain(dll, all[0].id);
    CHECK(now.size() == 3 && now[0].text == "Turn it off" && now[0].flags == MenuEntry::Checked && now[0].name == all[0].name);
    w.runMain(dll, all[1].id);
    CHECK(w.runMain(dll, all[0].id) == all);
}

static void switching(const WorkerOptions& opt, const std::string& dll, Stage gain, const Stage& hold) {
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
    for (auto& v : w.listVisuals(dll)) if (v.name == "Fixture switch") id = v.id;
    w.openVisual(dll, id);
    CHECK(level() == 0.5);
    w.openVisual(dll, id);
    CHECK(level() == 0.25);
    std::lock_guard lock(mutex);
    CHECK((told == std::vector<std::pair<uint32_t, bool>>{{0, true}, {0, false}}));
}

// A component's library in its window. We are the player.
static void viewing(const WorkerOptions& opt, const std::string& dll) {
    using Kind = PlayerCommand;
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<PlayerCommand> commands;
    PlayerState full; // what the player says once it is asked what is in the playlists
    int asked = 0;
    WorkerClient* player = nullptr;
    WorkerClient w(opt, {}, [&](PlayerCommand c) {
        std::lock_guard lock(mutex);
        if (c.kind == Kind::Entries) { ++asked; std::this_thread::sleep_for(300ms); return player->setPlayer(full); } // while it waits
        if (c.kind == Kind::Selection) return;
        commands.push_back(std::move(c));
        changed.notify_all();
    });
    player = &w;
    CHECK(w.listVersions(dll).size() == 1 && w.listVersions(dll)[0].name == "Bridge test fixture" && w.listVersions(dll)[0].version == "1" && w.listVersions(dll)[0].about == "Test DSPs for the component bridge.");
    CHECK(w.listViewers(dll).names == std::vector<std::string>{"Fixture library"} && w.listViewers(dll).folder == "fixture://");
    const auto wait = [&](size_t n) { std::unique_lock lock(mutex); CHECK(changed.wait_for(lock, 20s, [&] { return commands.size() >= n; })); CHECK(commands.size() == n); return commands; };

    PlayerState s;
    s.active = 1;
    s.number = 1;
    s.lists = {{1, "First", 0, true, false, {}}, {2, "Second", 2, true, true, {}}};
    full = s;
    full.number = 2;
    full.entries = true;
    full.lists[1].addresses = {{1, {}}};
    full.lists[1].addresses[0].second.path = "fixture://old";
    std::atomic<bool> closed{false};
    std::thread window([&] { w.openViewer(dll, "Fixture library", "Fixture"); closed = true; });
    w.setPlayer(s);
    const auto begun = std::chrono::steady_clock::now();
    const auto first = wait(8);
    CHECK(std::chrono::steady_clock::now() - begun < 8s); // it gives up after 10
    { std::lock_guard lock(mutex); CHECK(asked == 1); }
    const std::vector<uint32_t> kinds{Kind::Create, Kind::Insert, Kind::Erase, Kind::Insert, Kind::Rename, Kind::Activate, Kind::Focus, Kind::Play};
    for (size_t i = 0; i < kinds.size(); ++i) CHECK(first[i].kind == kinds[i] && first[i].list == first[0].list);
    const uint32_t key = first[0].list;
    CHECK(key >= kWorkerKeys && first[0].name == "Old" && first[0].index == 2 && first[2].entries == (std::vector<uint32_t>{0, 1}) && first[4].name == "New" && first[7].index == 1);
    const auto& tracks = first[3].tracks;
    CHECK(tracks.size() == 2 && tracks[0].path == "fixture://web/a" && tracks[0].known && tracks[0].length == 7 && tracks[1].path == "/tmp/b.lvt");
    CHECK(tracks[0].tags == (Fields{{"title", "Title of fixture://web/a"}}) || tracks[0].tags == (Fields{{"TITLE", "Title of fixture://web/a"}}));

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
    s.commands = 7;
    w.setPlayer(s); // from before the last one, so to be ignored
    std::this_thread::sleep_for(500ms);
    wait(8);
    s.commands = 8;
    w.setPlayer(s);
    const auto all = wait(9);
    CHECK(all[8].kind == Kind::Seek && all[8].seconds == 3);
    const auto last = wait(13); // after its question and its work
    CHECK(last[9].kind == Kind::Help && last[10].kind == Kind::Preferences && last[10].name == "Playback\nDecoding\nFixture page\nFixture below");
    CHECK(last[11].kind == Kind::Dropped && last[11].tracks.size() == 2 && last[11].tracks[0].path == "fixture://web/a" && last[11].tracks[0].length == 7 && last[11].tracks[1].path == "/tmp/b.lvt");
    CHECK(last[12].kind == Kind::Rename && last[12].name == "Worked");
    window.join();
    CHECK(closed && w.alive());

    std::thread again([&] { w.openViewer(dll, "Fixture library", "Fixture"); });
    for (int i = 0; i < 50; ++i) { // it may take a moment to appear
        try { w.raiseWindow(); break; } catch (const WorkerError&) { std::this_thread::sleep_for(100ms); }
    }
    w.closeWindow();
    again.join();
    CHECK_THROWS(w.openViewer(dll, "No library", "Fixture"), WorkerError);
}

// What a component hears of playback, for reporting it to a server
// Two workers start at once, and the component moves its files meanwhile: neither may read half of them
static void moving(const WorkerOptions& opt, const std::string& dll) {
    namespace fs = std::filesystem;
    char dir[] = "/tmp/luvar-move-XXXXXX";
    CHECK(mkdtemp(dir));
    const fs::path root = dir, mine = root / "foo_fixture/x64";
    fs::create_directories(mine / "data");
    fs::copy_file(dll.substr(0, 2) == "Z:" ? [&] { std::string p = dll.substr(2); std::replace(p.begin(), p.end(), '\\', '/'); return p; }() : dll, mine / "foo_dsp_fixture.dll");
    std::ofstream(mine / "data/moved.txt") << "whole";
    std::ofstream(root / "foo_fixture/.copied"); // the player has another copy
    setEnvironment("LUVAR_FIXTURE_MOVE", toWinePath((root / "to.txt").string()).c_str());
    const std::string moved = toWinePath((mine / "foo_dsp_fixture.dll").string());
    {
        WorkerClient first(opt), second(opt);
        std::thread other([&] { first.listen(moved); });
        std::this_thread::sleep_for(1000ms); // the first has copied it, and not read it yet
        second.listen(moved);
        other.join();
    }
    setEnvironment("LUVAR_FIXTURE_MOVE", nullptr);
    CHECK(!fs::exists(mine / "data"));
    size_t whole = 0;
    for (auto& e : fs::directory_iterator(root)) if (e.path().filename().string().starts_with("to.txt.")) { std::string read; std::ifstream(e.path()) >> read; CHECK(read == "whole"); ++whole; }
    CHECK(whole == 2);
    fs::remove_all(root);
}

static void listening(WorkerOptions opt, const std::string& dll) {
    char folder[] = "/tmp/luvar-listen-XXXXXX";
    CHECK(mkdtemp(folder));
    opt.settingsFolder = folder;
    std::string expected;
    const auto hears = [&](const std::string& more) {
        expected += more;
        std::string now;
        for (int i = 0; i < 80; ++i) {
            std::ifstream f(std::string(folder) + "/profile/heard.txt");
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
        CHECK(w.listens(dll));
        w.listen(dll);
        s.on = s.canSeek = true;
        s.started = 1;
        s.position = 3.5;
        s.track = {"Z:\\music\\a.flac", 0, true, 10, -6, NAN, NAN, NAN, {{"codec", "FLAC"}}, {{"title", "\u00dcbung"}, {"replaygain_track_gain", "-6 dB"}}};
        w.setPlayer(s);
        hears("starting\nnew file://Z:\\music\\a.flac|\u00dcbung|10\nhalf\n"); // time goes on by itself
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
        hears("new file://Z:\\music\\a.flac|Other song|10\n");
        s.on = false;
        w.setPlayer(s);
        hears("stop\n");
        s.on = true;
        s.started = 3;
        s.track.path = "fixture://web/a";
        w.setPlayer(s);
        hears("starting\nnew fixture://web/a|Other song|10\n");
    }
    hears("stop\n"); // as the worker ended
    {   // Another worker takes over, which is only told of the next track
        WorkerClient w(opt);
        w.listen(dll);
        s.reported = true;
        s.position = 4.5;
        w.setPlayer(s);
        std::this_thread::sleep_for(2500ms);
        s.reported = false;
        s.started = 4;
        s.position = 0;
        w.setPlayer(s);
        hears("new fixture://web/a|Other song|10\n");
    }
    std::filesystem::remove_all(folder);
}

int main(int argc, char** argv) {
    CHECK(argc >= 2);
    char* full = realpath(argv[1], nullptr);
    CHECK(full);
    const std::string dir = full;
    const bool is64 = dir.size() > 3 && dir.substr(dir.size() - 3) == "x64";
    WorkerOptions opt;
    opt.command = {"wine", dir + (is64 ? "/luvar-worker64.exe" : "/luvar-worker32.exe")};
    opt.workingDir = dir;
    const std::string dll = toWinePath(dir + "/foo_dsp_fixture.dll");
    auto pass = [](const char* name) { std::cout << "ok   " << name << std::endl; };

    std::atomic<int> events{0};
    auto t0 = Clock::now();
    WorkerClient c(opt, [&](uint32_t, const Bytes&) { ++events; });
    std::cout << c.ident() << ", " << c.pointerBits() << "-bit, first start "
              << std::chrono::duration<double>(Clock::now() - t0).count() << " s\n";
    CHECK(c.pointerBits() == (is64 ? 64u : 32u));

    auto dsps = c.listDsps(dll);
    CHECK(dsps.size() == 6);
    auto stage = [&](int which) {
        static const char* names[] = {"Gain", "Half Rate", "Hold", "Throws", "Crashes", "Preset Gain"};
        for (auto& d : dsps) if (d.name == std::string("Fixture: ") + names[which]) return Stage{dll, d.defaultPreset};
        CHECK(false);
        return Stage{};
    };
    pass("component lists its DSPs");

    filming(opt, dll);
    pass("visualisations draw one picture for each step of a film, however they are drawn");
    visualising(opt, dll);
    pass("visualisations are mirrored however they are drawn, with sound, menus and settings");
    standingStill(opt, dll);
    pass("a visualisation that stands still is told, and where");
    switching(opt, dll, stage(0), stage(2));
    pass("DSPs are switched off and on, also by components");
    inMenus(opt, dll);
    pass("commands in the menus of the window");
    selecting(opt, dll);
    pass("a panel hears what is selected, and tells where text goes");
    if (std::getenv("LUVAR_ONLY_VISUALS")) return 0;
    moving(opt, dll);
    pass("a component moves its files while another worker starts");
    if (std::getenv("LUVAR_ONLY_MOVING")) return 0;
    onTracks(opt, dll);
    pass("commands on tracks get their sound, and their tags are changed");
    decoding(c, dll);
    pass("decoder: tags, subsongs, seeking and samples are exact");

    mirroring(opt, dll);
    if (std::getenv("LUVAR_ONLY_MIRROR")) return 0;
    pass("a page of preferences is mirrored, used and applied without a window on the desktop");
    viewing(opt, dll);
    pass("library in a window: playlists, playing, questions, work in the background");

    { // A folder that only the component knows
        WorkerClient w(opt);
        size_t parts = 0;
        const auto list = [&](const char* address) {
            std::vector<TrackData> out;
            return w.listFolder(dll, address, [&](TrackData&& t) { out.push_back(std::move(t)); }, [&](size_t) { ++parts; }) ? std::optional(out) : std::nullopt;
        };
        const auto all = list("fixture://box");
        CHECK(all && all->size() == 1500 && parts == 2);
        CHECK(all->front().path == "fixture://box/1.mp3" && all->front().length == 7 && all->back().path == "fixture://box/More/1499.mp3");
        CHECK(all->back().tags == (Fields{{"title", "box/More/1499.mp3"}}));
        CHECK(!list("other://box") && !list("Z:\\tmp"));
        CHECK_THROWS(list("fixture://closed"), WorkerError);
        CHECK(list("fixture://box")->size() == 1500);
    }
    pass("a component's folder is listed with everything in it");
    { // Covers. One that takes long holds up neither files nor whoever does not want it any more
        WorkerClient w(opt);
        const auto cover = [&](const char* address, const std::function<bool()>& unwanted = {}) { const Bytes b = w.findArtwork(dll, address, unwanted); return std::string(b.begin(), b.end()); };
        CHECK(cover("fixture://web/a?b=c d") == "web/a?b=c d" && cover("fixture://none").empty() && cover("other://x").empty());
        CHECK_THROWS(cover("fixture://broken"), WorkerError);
        const auto start = std::chrono::steady_clock::now();
        const auto taken = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
        CHECK(cover("fixture://slow", [&] { return taken() > 0.2; }).empty() && taken() < 5);
        CHECK(w.openInput(dll, "fixture://local/nothing").subsongs == 1 && taken() < 5);
        CHECK(cover("fixture://next") == "next" && taken() > 5 && taken() < 20); // once the worker has given up on the slow one
    }
    pass("covers of what only a component knows");
    listening(opt, dll);
    pass("a component hears what is played, once");

    { // The fixture's page presses OK the first time, then Cancel
        char folder[] = "/tmp/luvar-settings-XXXXXX";
        CHECK(mkdtemp(folder));
        const std::string file = std::string(folder) + "/a.lvt";
        writeTestFile(file, 10, 1);
        WorkerOptions keeps = opt;
        keeps.settingsFolder = folder;
        const auto settings = [&](WorkerClient& w) {
            for (auto& [name, value] : w.openInput(dll, toWinePath(file)).tech) if (name == "settings") return value;
            return std::string();
        };
        WorkerClient first(keeps), other(keeps);
        const auto pages = first.listSettings(dll);
        const auto page = [&](const SettingsPage& p) { return uint32_t(std::find(pages.begin(), pages.end(), p) - pages.begin()); };
        const uint32_t above = page({"Playback", "Decoding", "Fixture page"}), below = page({"Playback", "Decoding", "Fixture page", "Fixture below"});
        const auto seen = [&](WorkerClient& w) { for (auto& [name, value] : w.openInput(dll, toWinePath(file)).tech) if (name == "below") return value; return std::string(); };
        CHECK(pages.size() == 4 && above < 3 && below < 3 && pages[3] == (SettingsPage{"Advanced", "Decoding", "Fixture: Check"}));
        CHECK(settings(first) == "0 0 1" && settings(other) == "0 0 1");
        CHECK(first.openSettings(dll, "Fixture", above) && settings(first) == "7 9 0" && seen(first) == "0");
        CHECK(!first.openSettings(dll, "Fixture", below) && settings(first) == "7 9 0" && seen(first) == "1"); // cancelled, with the other page in sight
        WorkerClient later(keeps);
        CHECK(settings(later) == "7 9 0" && !later.openSettings(dll, "Fixture"));
        CHECK(settings(other) == "0 0 1"); // as it was started before
        { // Each of two that run at once changes another one of the old kind, which are all in one file
            const auto too = [&](WorkerClient& w) { for (auto& [name, value] : w.openInput(dll, toWinePath(file)).tech) if (name == "older_too") return value; return std::string(); };
            WorkerClient x(keeps), y(keeps);
            CHECK(settings(x) == "7 9 0" && settings(y) == "7 9 0" && too(x) == "0");
            const auto change = [&](WorkerClient& w, const std::string& name) {
                writeTestFile(folder + ("/" + name), 10, 1);
                w.openInput(dll, toWinePath(folder + ("/" + name)));
                return w.openSettings(dll, "Fixture", above); // cancelled, but whatever changed is saved
            };
            CHECK(change(x, "too5.lvt") && change(y, "older3.lvt") && settings(y) == "7 3 0" && too(y) == "0");
            WorkerClient z(keeps);
            CHECK(settings(z) == "7 3 0" && too(z) == "5");
        }
        std::filesystem::remove_all(folder);
        pass("component settings are shown, kept, and seen by new workers");
    }

    auto in = noise(44100, 2, 4096);
    c.setChain({stage(Gain)});
    auto out = c.process(in).chunks;
    CHECK(out.size() == 1 && out[0].rate == 44100 && out[0].channelMask == 3 && out[0].samples.size() == in[0].samples.size());
    for (size_t i = 0; i < in[0].samples.size(); ++i) CHECK(out[0].samples[i] == in[0].samples[i] * 0.5);
    pass("gain is bit-exact, stdout noise is harmless");

    c.setChain({});
    auto surround = noise(192000, 6, 1000);
    CHECK(c.process(surround).chunks[0].samples == surround[0].samples);
    pass("empty chain passes 5.1 through unchanged");

    c.setChain({stage(HalfRate), stage(Gain)});
    out = c.process(noise(96000, 2, 4096)).chunks;
    CHECK(out.size() == 1 && out[0].rate == 48000 && out[0].frames() == 2048);
    pass("rate change is reported");

    c.setChain({stage(Hold)});
    auto held = c.process(in);
    CHECK(held.chunks.empty()); CHECK(std::fabs(held.latency - 4096 / 44100.0) < 1e-9);
    out = c.process({}, kEndOfTrack | kFlush).chunks;
    CHECK(out.size() == 1 && out[0].samples == in[0].samples);
    pass("tail is drained and latency reported");

    c.process(in); c.reset();
    CHECK(c.process({}, kFlush).chunks.empty());
    pass("reset drops state");

    c.setChain({stage(Throws)});
    CHECK_THROWS(c.process(in), WorkerError); CHECK(c.alive());
    CHECK_THROWS(c.listDsps("Z:\\nonexistent.dll"), WorkerError);
    CHECK_THROWS(c.setChain({{dll, Bytes(16, 0)}}), WorkerError);
    CHECK_THROWS(c.preset(5), WorkerError);
    if (argc > 2) CHECK_THROWS(c.listDsps(toWinePath(std::string(realpath(argv[2], nullptr)) + "/foo_dsp_fixture.dll")), WorkerError);
    pass("errors leave the worker usable");

    // The dialog applies x0.25 as it opens. Audio must keep flowing until it is closed.
    c.setChain({stage(PresetGain)});
    std::atomic<bool> closed{false};
    Bytes saved;
    std::thread dialog([&] { saved = c.configure(0); closed = true; });
    while (!events) std::this_thread::sleep_for(5ms);
    int blocks = 0;
    double worst = 0;
    for (auto end = Clock::now() + 1s; Clock::now() < end; ++blocks) {
        auto t = Clock::now();
        out = c.process(in).chunks;
        worst = std::max(worst, std::chrono::duration<double, std::milli>(Clock::now() - t).count());
    }
    CHECK(!closed);
    CHECK(out[0].samples[7] == in[0].samples[7] * 0.25);
    for (int i = 0; i < 40 && !closed; ++i) { // no window manager here, so address the window directly
        if (std::system("w=$(xdotool search --name 'Fixture settings' | head -1); [ -n \"$w\" ] && xdotool windowfocus $w key --window $w Return") != 0) {}
        std::this_thread::sleep_for(250ms);
    }
    CHECK(closed);
    dialog.join();
    std::cout << "     " << blocks << " blocks while the dialog was open, slowest " << worst << " ms\n";
    pass("audio runs while a settings dialog is open");

    { // A new process gets the saved preset back.
        WorkerClient fresh(opt);
        fresh.setChain({{dll, saved}});
        CHECK(fresh.preset(0) == saved);
        CHECK(fresh.process(in).chunks[0].samples[7] == in[0].samples[7] * 0.25);
        pass("preset survives a restart");
    }
    {
        ChainHost h(opt, {stage(Gain)});
        CHECK(h.process(in).chunks[0].samples[7] == in[0].samples[7] * 0.5);
        ::kill(h.pid(), SIGKILL);
        auto t = Clock::now();
        while (h.state() == ChainHost::State::Running && Clock::now() - t < 5s) h.process(in);
        CHECK(h.process(in).chunks[0].samples == in[0].samples);
        while (h.state() == ChainHost::State::Restarting && Clock::now() - t < 30s) std::this_thread::sleep_for(5ms);
        CHECK(h.state() == ChainHost::State::Running);
        std::cout << "     recovered in " << std::chrono::duration<double>(Clock::now() - t).count() << " s\n";
        CHECK(h.process(in).chunks[0].samples[7] == in[0].samples[7] * 0.5);
        pass("killed worker is bypassed, then replaced");
    }
    for (const bool abort : {false, true}) { // by a bad address, or as it gives up itself
        if (abort) setenv("LUVAR_FIXTURE_ABORT", "1", 1);
        ChainHost h(opt, {stage(Crashes)});
        auto t = Clock::now();
        while (h.state() != ChainHost::State::GaveUp && Clock::now() - t < 60s) {
            CHECK(h.process(in).chunks[0].samples == in[0].samples);
            std::this_thread::sleep_for(5ms);
        }
        CHECK(h.state() == ChainHost::State::GaveUp);
        unsetenv("LUVAR_FIXTURE_ABORT");
        pass(abort ? "component that always gives up ends up bypassed" : "component that always crashes ends up bypassed");
    }

    {
        setenv("LUVAR_FIXTURE_LONG", "1", 1);
        WorkerClient w(opt);
        w.setChain({stage(Crashes)});
        for (int i = 0; i < 10; ++i) CHECK(w.process(in).chunks[0].samples == in[0].samples);
        CHECK(w.alive());
        unsetenv("LUVAR_FIXTURE_LONG");
        pass("component that has no room for a long text goes on");
    }

    auto big = noise(192000, 2, 4096);
    c.setChain({stage(Gain), stage(PresetGain), stage(Gain), stage(PresetGain)});
    std::vector<double> ms;
    auto start = Clock::now();
    for (int i = 0; i < 2000; ++i) {
        auto t = Clock::now();
        c.process(big);
        ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t).count());
    }
    double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    std::sort(ms.begin(), ms.end());
    std::cout << "     4 DSPs, 192 kHz stereo: " << 2000 * 4096 / 192000.0 / elapsed << "x real time, block p50 " << ms[1000]
              << " ms, p99 " << ms[1980] << " ms, max " << ms.back() << " ms (block = 21.3 ms of audio)\n";
    CHECK(2000 * 4096 / 192000.0 / elapsed >= 10);
    pass("faster than 10x real time");
}
