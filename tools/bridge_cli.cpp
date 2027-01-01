// Runs a WAV file through DSP components and reports speed and correctness.
#include "bridge/chain_host.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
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

void writeWav(const std::string& path, const Chunk& c, bool pcm24 = false) { // else 32-bit float
    Writer w;
    const uint32_t width = pcm24 ? 3 : 4;
    uint32_t bytes = uint32_t(c.samples.size() * width);
    auto u16 = [&](uint32_t v) { uint16_t x = uint16_t(v); w.raw(&x, 2); };
    w.raw("RIFF", 4); w.u32(36 + bytes); w.raw("WAVEfmt ", 8); w.u32(16);
    u16(pcm24 ? 1 : 3); u16(c.channels); w.u32(c.rate); w.u32(c.rate * c.channels * width); u16(c.channels * width); u16(width * 8);
    w.raw("data", 4); w.u32(bytes);
    for (double s : c.samples) {
        if (pcm24) { const auto v = int32_t(std::lrint(std::clamp(s * 8388608.0, -8388608.0, 8388607.0))); w.raw(&v, 3); }
        else { const float v = float(s); w.raw(&v, 4); }
    }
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
        "  bridge-cli --worker CMD... -- run IN.wav[,IN2.wav...] OUT.wav STAGE[,STAGE...]\n"
        "  bridge-cli --worker CMD... -- configure STAGE OUT.preset\n"
        "  bridge-cli --worker CMD... -- settings DLL [FOLDER]\n"
        "  bridge-cli --worker CMD... -- inputs DLL\n"
        "  bridge-cli --worker luvar-host -- describe SO [FILE.qml]\n"
        "  bridge-cli --worker CMD... -- decode DLL FILE[#SUBSONG] OUT.wav [dsd]\n"
        "CMD is wine .../luvar-worker64.exe, or luvar-host for a .so compiled for Linux.\n"
        "STAGE is DLL[#N][@FILE.preset]; #N picks the Nth DSP in a component (default 0).\n"
        "settings opens the component's preferences and keeps them in FOLDER.\n"
        "describe checks the description of a component's windows, which is beside it or FILE, and prints its pages.\n"
        "dsd keeps DSD files as DoP in a 24-bit file instead of converting them.\n"
        "Several inputs play as consecutive tracks. LUVAR_WINEPREFIX overrides the Wine prefix.\n";
    std::exit(2);
}

std::string wholePath(const std::string& path) {
    char* full = realpath(path.c_str(), nullptr);
    std::string result = full ? full : path.find("://") != path.npos ? path : std::filesystem::absolute(path).string();
    std::free(full);
    return result;
}

std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> parts;
    for (size_t p = 0; p <= s.size();) {
        size_t e = std::min(s.find(',', p), s.size());
        parts.push_back(s.substr(p, e - p));
        p = e + 1;
    }
    return parts;
}

Stage resolve(WorkerClient& c, std::string spec) {
    std::string presetFile;
    if (auto at = spec.rfind('@'); at != std::string::npos) { presetFile = spec.substr(at + 1); spec.resize(at); }
    auto hash = spec.rfind('#');
    std::string path = wholePath(spec.substr(0, hash));
    size_t index = hash == std::string::npos ? 0 : std::stoul(spec.substr(hash + 1));
    auto dsps = c.listDsps(path);
    if (index >= dsps.size()) throw std::runtime_error(spec + ": component has " + std::to_string(dsps.size()) + " DSPs");
    std::cout << "stage: " << dsps[index].name << "\n";
    if (presetFile.empty()) return {path, dsps[index].defaultPreset};
    std::ifstream f(presetFile, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + presetFile);
    return {path, Bytes((std::istreambuf_iterator<char>(f)), {})};
}

// The pages that a component describes, as text. Whether there is nothing wrong with them
bool describe(const WorkerOptions& opt, std::string so, const std::string& file) {
    struct Passing { // the component beside another description
        std::string folder;
        ~Passing() { std::error_code none; if (!folder.empty()) std::filesystem::remove_all(folder, none); }
    } passing;
    if (!file.empty()) {
        std::string folder = (std::filesystem::temp_directory_path() / "luvar-describe-XXXXXX").string();
        if (!mkdtemp(folder.data())) throw std::runtime_error("cannot write in " + folder);
        passing.folder = folder;
        const auto name = std::filesystem::path(so).filename();
        const std::filesystem::path in = folder;
        std::filesystem::copy_file(so, in / name);
        std::filesystem::copy_file(file, (in / name).replace_extension(".qml"));
        so = (in / name).string();
    }
    std::mutex mutex;
    std::condition_variable came;
    std::vector<ViewEvent> events;
    WorkerClient c(opt, {}, {}, {}, {}, {}, [&](ViewEvent e) { { std::lock_guard lock(mutex); events.push_back(std::move(e)); } came.notify_all(); });
    bool good = true, any = false;
    static const char* const kKinds[] = {"?", "Group", "Note", "Status", "Text", "Lines", "Password", "Number", "Toggle", "Choice", "Button", "Table", "Folder"};
    for (auto& d : c.listDsps(so)) if (d.hasConfig) { any = true; std::cout << "Settings of the DSP " << d.name << "\n"; }
    for (auto& d : c.listDescribed(so)) {
        if (d.kind != Described::Page) continue;
        any = true;
        const bool problems = d.name.rfind("Problems in ", 0) == 0;
        good &= !problems;
        std::string place;
        for (auto& p : d.place) place += (place.empty() ? "" : " > ") + p;
        std::cout << (problems ? d.name : place) << "\n";
        const uint32_t view = c.openDescribed(so, d.id);
        std::unique_lock lock(mutex);
        const auto at = [&] { return std::find_if(events.begin(), events.end(), [&](auto& e) { return e.view == view && (e.kind == ViewEvent::Controls || e.kind == ViewEvent::Closed); }); };
        if (!came.wait_for(lock, std::chrono::seconds(10), [&] { return at() != events.end(); })) throw std::runtime_error("the page does not open");
        for (auto& k : at()->controls) {
            if (problems) { std::cout << "  " << k.label << "\n"; continue; }
            if (k.kind == 3 && k.label.empty()) continue; // nothing was said yet
            std::cout << (k.kind == 1 ? "  " : "    ") << (k.kind < std::size(kKinds) ? kKinds[k.kind] : "?") << "  " << k.label;
            if (k.kind == 9 && k.options.size() <= 1 && k.flags & 1) std::cout << (k.options.empty() ? "" : " = " + k.options[0]) << "  [filled by the component]";
            else if (k.kind == 9) {
                const size_t which = size_t(std::atoi(k.value.c_str()));
                std::cout << (k.value != "-1" && which < k.options.size() ? " = " + k.options[which] : " = none of these") << "  [";
                for (size_t i = 0; i < k.options.size(); ++i) std::cout << (i ? ", " : "") << k.options[i];
                std::cout << "]";
            } else if (k.kind == 8) std::cout << (k.value == "1" ? " = on" : " = off");
            else if (!k.value.empty()) std::cout << " = " << k.value << (k.suffix.empty() ? "" : " " + k.suffix);
            std::cout << (k.flags & 1 ? "  (off)" : "") << "\n";
        }
    }
    if (!any) std::cout << "It has no pages and no dialogs.\n";
    return good;
}

} // namespace

int main(int argc, char** argv) try {
    WorkerOptions opt;
    int i = 1;
    if (argc < 2 || std::string(argv[i++]) != "--worker") usage();
    while (i < argc && std::string(argv[i]) != "--") opt.command.emplace_back(argv[i++]);
    std::vector<std::string> a(argv + std::min(i + 1, argc), argv + argc);
    if (a.empty()) usage();
    opt.native = !opt.command.empty() && std::filesystem::path(opt.command[0]).filename() == "luvar-host";

    if (a[0] == "settings" && a.size() == 3) opt.settingsFolder = std::filesystem::absolute(a[2]).string();

    if (a[0] == "describe" && (a.size() == 2 || a.size() == 3)) return describe(opt, wholePath(a[1]), a.size() == 3 ? a[2] : "") ? 0 : 1;

    auto t0 = Clock::now();
    auto seconds = [](auto d) { return std::chrono::duration<double>(d).count(); };
    WorkerClient c(opt);
    std::cout << "worker: " << c.ident() << ", started in " << seconds(Clock::now() - t0) << " s\n";

    if (a[0] == "list" && a.size() == 2) {
        for (auto& d : c.listDsps(wholePath(a[1]))) std::cout << d.guid << "  " << d.name << (d.hasConfig ? "  [configurable]" : "") << "\n";
    } else if (a[0] == "settings" && (a.size() == 2 || a.size() == 3)) {
        const auto pages = c.listSettings(wholePath(a[1]));
        for (auto& p : pages) {
            std::cout << "page: ";
            for (size_t i = 0; i < p.size(); ++i) std::cout << (i ? " > " : "") << p[i];
            std::cout << "\n";
        }
        std::cout.flush();
        if (!pages.empty()) std::cout << (c.openSettings(wholePath(a[1]), "Component settings") ? "changed\n" : "not changed\n");
    } else if (a[0] == "inputs" && a.size() == 2) {
        auto list = c.listInputs(wholePath(a[1]));
        for (auto& n : list.inputs) std::cout << n.guid << "  " << n.name << "\n";
        for (auto& m : list.masks) std::cout << m << "\n";
    } else if (a[0] == "decode" && (a.size() == 4 || (a.size() == 5 && a[4] == "dsd"))) {
        const bool dsd = a.size() == 5; // DSD as DoP, which must stay in integers
        std::string file = a[2];
        uint32_t subsong = 0;
        if (auto hash = file.rfind('#'); hash != std::string::npos && !std::ifstream(file)) {
            subsong = uint32_t(std::stoul(file.substr(hash + 1)));
            file.resize(hash);
        }
        auto o = c.openInput(wholePath(a[1]), wholePath(file), subsong, (dsd ? kDsd : kPlayback) | kNoLooping);
        std::cout << "subsong " << subsong << " of " << o.subsongs << ", " << o.length << " s" << (o.canSeek ? "" : ", cannot seek") << "\n";
        for (auto* fields : {&o.tech, &o.tags}) for (auto& [name, value] : *fields) std::cout << "  " << name << " = " << value << "\n";
        Chunk out;
        auto start = Clock::now();
        for (;;) {
            auto chunks = c.readInput(o.handle, 16384);
            if (chunks.empty()) break;
            for (auto& k : chunks) {
                if (!out.rate) { out.rate = k.rate; out.channels = k.channels; out.channelMask = k.channelMask; }
                if (k.rate != out.rate || k.channels != out.channels) throw std::runtime_error("format changed mid-stream");
                out.samples.insert(out.samples.end(), k.samples.begin(), k.samples.end());
            }
        }
        const double elapsed = seconds(Clock::now() - start);
        if (!out.rate) throw std::runtime_error("no audio decoded");
        const double length = double(out.frames()) / out.rate;
        std::cout << "out: " << out.rate << " Hz, " << out.channels << " ch, " << out.frames() << " frames, " << length << " s, peak " << peakDb(out.samples) << " dBFS\n"
                  << "speed: " << length / elapsed << "x real time\n";
        writeWav(a[3], out, dsd);
    } else if (a[0] == "configure" && a.size() == 3) {
        c.setChain({resolve(c, a[1])});
        Bytes preset = c.configure(0);
        std::ofstream f(a[2], std::ios::binary);
        f.write(reinterpret_cast<const char*>(preset.data()), std::streamsize(preset.size()));
        if (!f) throw std::runtime_error("cannot write " + a[2]);
        std::cout << "preset: " << preset.size() << " bytes\n";
    } else if (a[0] == "run" && a.size() == 4) {
        std::vector<Wav> tracks;
        for (auto& path : split(a[1])) tracks.push_back(readWav(path));
        std::vector<Stage> stages;
        for (auto& spec : split(a[3])) stages.push_back(resolve(c, spec));
        c.setChain(stages);
        Chunk out;
        std::vector<double> ms;
        double latency = 0, length = 0;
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
        for (size_t n = 0; n < tracks.size(); ++n) {
            const Wav& in = tracks[n];
            length += double(in.audio.frames()) / in.audio.rate;
            for (size_t f = 0; f < in.audio.frames(); f += kFrames) {
                size_t count = std::min(kFrames, in.audio.frames() - f) * in.audio.channels;
                Chunk k{in.audio.rate, in.audio.channels, in.audio.channelMask, {}};
                auto from = in.audio.samples.begin() + std::ptrdiff_t(f * in.audio.channels);
                k.samples.assign(from, from + std::ptrdiff_t(count));
                auto t = Clock::now();
                take(c.process({k}));
                ms.push_back(seconds(Clock::now() - t) * 1e3);
            }
            std::cout << "in:  " << in.audio.rate << " Hz, " << in.audio.channels << " ch, " << double(in.audio.frames()) / in.audio.rate << " s, peak " << peakDb(in.audio.samples) << " dBFS\n";
            if (n + 1 < tracks.size()) take(c.process({}, kEndOfTrack));
        }
        take(c.process({}, kEndOfTrack | kFlush));
        double elapsed = seconds(Clock::now() - start);
        std::sort(ms.begin(), ms.end());
        std::cout << "out: " << out.rate << " Hz, " << out.channels << " ch, " << (out.rate ? double(out.frames()) / out.rate : 0) << " s, peak " << peakDb(out.samples) << " dBFS\n"
                  << "speed: " << length / elapsed << "x real time; block p50 " << (ms.empty() ? 0 : ms[ms.size() / 2]) << " ms, max " << (ms.empty() ? 0 : ms.back()) << " ms; DSP latency " << latency << " s\n";
        if (out.rate) writeWav(a[2], out);
    } else usage();
} catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
}
