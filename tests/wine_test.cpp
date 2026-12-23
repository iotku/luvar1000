// Runs the real worker and a real component under Wine.
// usage: wine-test BUILD_DIR (worker/build/x64 or worker/build/Win32) [WRONG_ARCH_BUILD_DIR]
#include "bridge/chain_host.h"
#include "check.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <iostream>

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
    {
        ChainHost h(opt, {stage(Crashes)});
        auto t = Clock::now();
        while (h.state() != ChainHost::State::GaveUp && Clock::now() - t < 60s) {
            CHECK(h.process(in).chunks[0].samples == in[0].samples);
            std::this_thread::sleep_for(5ms);
        }
        CHECK(h.state() == ChainHost::State::GaveUp);
        pass("component that always crashes ends up bypassed");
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
