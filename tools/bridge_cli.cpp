// Runs a WAV file through Windows DSP components and reports speed and correctness.
#include "bridge/chain_host.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace lv::bridge;
using Clock = std::chrono::steady_clock;

namespace {

struct Wav { Chunk audio; uint32_t bits = 0; bool isFloat = false; };

uint32_t le(const uint8_t* p, int n) { uint32_t v = 0; for (int i = 0; i < n; ++i) v |= uint32_t(p[i]) << (8 * i); return v; }

Wav readWav(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);
    Bytes d((std::istreambuf_iterator<char>(f)), {});
    if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(&d[8], "WAVE", 4)) throw std::runtime_error("not a WAV file: " + path);
    Wav w;
    for (size_t pos = 12; pos + 8 <= d.size();) {
        size_t size = le(&d[pos + 4], 4), body = pos + 8;
        size = std::min(size, d.size() - body);
        if (!std::memcmp(&d[pos], "fmt ", 4) && size >= 16) {
            uint32_t tag = le(&d[body], 2);
            w.audio.channels = le(&d[body + 2], 2); w.audio.rate = le(&d[body + 4], 4); w.bits = le(&d[body + 14], 2);
            if (tag == 0xFFFE && size >= 40) { w.audio.channelMask = le(&d[body + 20], 4); tag = le(&d[body + 24], 2); }
            w.isFloat = tag == 3;
            if ((tag != 1 && tag != 3) || (w.isFloat ? w.bits != 32 : w.bits != 16 && w.bits != 24 && w.bits != 32)) throw std::runtime_error("unsupported WAV format");
        } else if (!std::memcmp(&d[pos], "data", 4)) {
            if (!w.bits || !w.audio.channels || w.audio.channels > kMaxChannels) throw std::runtime_error("bad WAV header");
            size_t step = w.bits / 8, n = size / step / w.audio.channels * w.audio.channels;
            w.audio.samples.resize(n);
            for (size_t i = 0; i < n; ++i) {
                uint32_t raw = le(&d[body + i * step], int(step));
                if (w.isFloat) { float v; std::memcpy(&v, &raw, 4); w.audio.samples[i] = v; }
                else w.audio.samples[i] = double(int32_t(raw << (32 - w.bits))) / 2147483648.0;
            }
            if (!w.audio.channelMask) w.audio.channelMask = w.audio.channels == 1 ? 4 : (1u << w.audio.channels) - 1;
            return w;
        }
        pos = body + size + (size & 1);
    }
    throw std::runtime_error("no audio data in " + path);
}

void writeWav(const std::string& path, const Chunk& c) { // 32-bit float
    Writer w;
    uint32_t bytes = uint32_t(c.samples.size() * 4);
    auto u16 = [&](uint32_t v) { uint16_t x = uint16_t(v); w.raw(&x, 2); };
    w.raw("RIFF", 4); w.u32(36 + bytes); w.raw("WAVEfmt ", 8); w.u32(16);
    u16(3); u16(c.channels); w.u32(c.rate); w.u32(c.rate * c.channels * 4); u16(c.channels * 4); u16(32);
    w.raw("data", 4); w.u32(bytes);
    for (double s : c.samples) { float v = float(s); w.raw(&v, 4); }
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(w.data.data()), std::streamsize(w.data.size()));
    if (!f) throw std::runtime_error("cannot write " + path);
}

double peakDb(const std::vector<double>& s) {
    double p = 0;
    for (double v : s) p = std::max(p, std::fabs(v));
    return p > 0 ? 20 * std::log10(p) : -INFINITY;
}

[[noreturn]] void usage() {
    std::cerr << "usage:\n"
        "  bridge-cli --worker CMD... -- list DLL\n"
        "  bridge-cli --worker CMD... -- run IN.wav OUT.wav DLL[#N][,DLL[#N]...]\n"
        "  bridge-cli --worker CMD... -- configure DLL[#N]\n"
        "#N picks the Nth DSP in a component (default 0). WINEPREFIX is respected.\n";
    std::exit(2);
}

Stage resolve(WorkerClient& c, const std::string& spec) {
    auto hash = spec.rfind('#');
    std::string path = toWinePath(std::string(realpath(spec.substr(0, hash).c_str(), nullptr) ?: spec.substr(0, hash).c_str()));
    size_t index = hash == std::string::npos ? 0 : std::stoul(spec.substr(hash + 1));
    auto dsps = c.listDsps(path);
    if (index >= dsps.size()) throw std::runtime_error(spec + ": component has " + std::to_string(dsps.size()) + " DSPs");
    std::cout << "stage: " << dsps[index].name << "\n";
    return {path, dsps[index].defaultPreset};
}

} // namespace

int main(int argc, char** argv) try {
    WorkerOptions opt;
    int i = 1;
    if (argc < 2 || std::string(argv[i++]) != "--worker") usage();
    while (i < argc && std::string(argv[i]) != "--") opt.command.emplace_back(argv[i++]);
    std::vector<std::string> a(argv + std::min(i + 1, argc), argv + argc);
    if (a.empty()) usage();

    auto t0 = Clock::now();
    auto seconds = [](auto d) { return std::chrono::duration<double>(d).count(); };
    WorkerClient c(opt);
    std::cout << "worker: " << c.ident() << ", started in " << seconds(Clock::now() - t0) << " s\n";

    if (a[0] == "list" && a.size() == 2) {
        for (auto& d : c.listDsps(toWinePath(a[1]))) std::cout << d.guid << "  " << d.name << (d.hasConfig ? "  [configurable]" : "") << "\n";
    } else if (a[0] == "configure" && a.size() == 2) {
        c.setChain({resolve(c, a[1])});
        std::cout << "preset: " << c.configure(0).size() << " bytes\n";
    } else if (a[0] == "run" && a.size() == 4) {
        Wav in = readWav(a[1]);
        std::vector<Stage> stages;
        for (size_t p = 0; p <= a[3].size();) {
            size_t e = std::min(a[3].find(',', p), a[3].size());
            stages.push_back(resolve(c, a[3].substr(p, e - p)));
            p = e + 1;
        }
        c.setChain(stages);
        Chunk out;
        std::vector<double> ms;
        double latency = 0;
        auto take = [&](const ProcessResult& r) {
            latency = std::max(latency, r.latency);
            for (auto& k : r.chunks) {
                if (!out.rate) { out.rate = k.rate; out.channels = k.channels; out.channelMask = k.channelMask; }
                if (k.rate != out.rate || k.channels != out.channels) throw std::runtime_error("format changed mid-stream");
                out.samples.insert(out.samples.end(), k.samples.begin(), k.samples.end());
            }
        };
        constexpr size_t kFrames = 4096;
        auto start = Clock::now();
        for (size_t f = 0; f < in.audio.frames(); f += kFrames) {
            size_t n = std::min(kFrames, in.audio.frames() - f) * in.audio.channels;
            Chunk k{in.audio.rate, in.audio.channels, in.audio.channelMask, {}};
            auto from = in.audio.samples.begin() + std::ptrdiff_t(f * in.audio.channels);
            k.samples.assign(from, from + std::ptrdiff_t(n));
            auto t = Clock::now();
            take(c.process({k}));
            ms.push_back(seconds(Clock::now() - t) * 1e3);
        }
        take(c.process({}, kEndOfTrack | kFlush));
        double elapsed = seconds(Clock::now() - start), length = double(in.audio.frames()) / in.audio.rate;
        std::sort(ms.begin(), ms.end());
        std::cout << "in:  " << in.audio.rate << " Hz, " << in.audio.channels << " ch, " << length << " s, peak " << peakDb(in.audio.samples) << " dBFS\n"
                  << "out: " << out.rate << " Hz, " << out.channels << " ch, " << (out.rate ? double(out.frames()) / out.rate : 0) << " s, peak " << peakDb(out.samples) << " dBFS\n"
                  << "speed: " << length / elapsed << "x real time; block p50 " << (ms.empty() ? 0 : ms[ms.size() / 2]) << " ms, max " << (ms.empty() ? 0 : ms.back()) << " ms; DSP latency " << latency << " s\n";
        if (out.rate) writeWav(a[2], out);
    } else usage();
} catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
}
