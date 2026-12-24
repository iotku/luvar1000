// Converts files from the command line.
#include "convert/converter.h"
#include "core/file_names.h"
#include "library/library.h"

#include <algorithm>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <thread>
#include <unistd.h>

using namespace lv;

namespace {

std::atomic<bool> g_stop{false};

[[noreturn]] void usage(int code) {
    std::string names;
    for (auto& f : convert::formats()) names += (names.empty() ? "" : ", ") + std::string(f.name);
    std::fprintf(code ? stderr : stdout,
                 "usage: luvar-convert [options] FILE...\n"
                 "Files may be audio, or cue sheets (.cue or in a file's tags), which give one file per track.\n"
                 "  -f, --format NAME     %s; default flac\n"
                 "  -o, --output FOLDER   default: beside each file\n"
                 "  -p, --pattern FORMAT  title formatting for the names; / makes folders\n"
                 "      --portable        no characters in names that Windows does not allow\n"
                 "      --bits N          lossless formats: 16, 24 or 32; default: as the source\n"
                 "      --bitrate K       lossy formats, in kbit/s\n"
                 "      --quality Q       the encoder's own scale\n"
                 "      --rate HZ         convert the sample rate\n"
                 "      --replaygain MODE track or album: apply the gain stored in the tags\n"
                 "      --preamp DB       with --replaygain\n"
                 "      --overwrite       replace existing files; never the originals\n"
                 "  -j, --jobs N          files at once; default: one per processor, one with --dsp\n"
                 "      --worker COMMAND, --decoder DLL, --dsp DLL[#N]   as for luvar-play\n", names.c_str());
    std::exit(code);
}

std::string absolute(const std::string& path) {
    char full[PATH_MAX];
    return realpath(path.c_str(), full) ? full : path;
}

} // namespace

int main(int argc, char** argv) try {
    convert::Settings settings;
    std::string folder, pattern, worker;
    std::vector<std::string> files, decoders, dsps;
    size_t jobs = 0;
    bool portable = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&]() -> std::string { if (++i >= argc) usage(2); return argv[i]; };
        if (a == "-h" || a == "--help") usage(0);
        else if (a == "-f" || a == "--format") settings.encoding.format = value();
        else if (a == "-o" || a == "--output") folder = value();
        else if (a == "-p" || a == "--pattern") pattern = value();
        else if (a == "--portable") portable = true;
        else if (a == "--bits") settings.encoding.bits = uint32_t(std::atoi(value().c_str()));
        else if (a == "--bitrate") settings.encoding.bitrate = std::atoi(value().c_str());
        else if (a == "--quality") settings.encoding.quality = std::atof(value().c_str());
        else if (a == "--rate") settings.rate = uint32_t(std::atoi(value().c_str()));
        else if (a == "--replaygain") {
            const std::string m = value();
            if (m != "track" && m != "album") usage(2);
            settings.replayGain.use = m == "track" ? audio::ReplayGainMode::Use::Track : audio::ReplayGainMode::Use::Album;
        }
        else if (a == "--preamp") settings.replayGain.preamp = std::atof(value().c_str());
        else if (a == "--overwrite") settings.replace = true;
        else if (a == "-j" || a == "--jobs") jobs = size_t(std::max(1, std::atoi(value().c_str())));
        else if (a == "--worker") worker = value();
        else if (a == "--decoder") decoders.push_back(absolute(value()));
        else if (a == "--dsp") dsps.push_back(value());
        else if (a.size() > 1 && a[0] == '-') usage(2);
        else files.push_back(absolute(a));
    }
    if (files.empty()) usage(2);
    const auto& format = convert::formatInfo(settings.encoding.format);
    if ((!decoders.empty() || !dsps.empty()) && worker.empty()) throw audio::Error("--decoder and --dsp need --worker");
    bridge::WorkerOptions options;
    for (size_t at = 0; at < worker.size();) {
        const size_t end = std::min(worker.find(' ', at), worker.size());
        if (end > at) options.command.push_back(worker.substr(at, end - at));
        at = end + 1;
    }
    audio::ComponentDecoders components(options, decoders);
    const convert::Open open = [&](const audio::Track& t) { return components.handles(t.path) ? components.open(t, false) : audio::openNative(t); };
    std::unique_ptr<bridge::WorkerClient> dsp; // if it dies, conversion fails rather than go on without it
    if (!dsps.empty()) {
        jobs = 1;
        dsp = std::make_unique<bridge::WorkerClient>(options);
        std::vector<bridge::Stage> stages;
        for (auto& spec : dsps) {
            const size_t hash = spec.rfind('#');
            const size_t n = hash == std::string::npos ? 0 : size_t(std::atol(spec.c_str() + hash + 1));
            const std::string path = bridge::toWinePath(absolute(spec.substr(0, hash)));
            auto list = dsp->listDsps(path);
            if (n >= list.size()) throw audio::Error(spec + ": no such DSP");
            stages.push_back({path, list[n].defaultPreset});
        }
        dsp->setChain(stages);
    }

    struct Job { core::Track track; std::string out; };
    std::vector<Job> work;
    std::set<std::string> taken;
    int failed = 0;
    for (auto& f : files) {
        try {
            std::vector<core::Track> tracks;
            if (components.handles(f)) {
                const auto source = components.open({f}, false);
                core::Track t;
                t.path = f;
                t.tags = source->info().tags;
                tracks.push_back(std::move(t));
            } else tracks = library::readTracks(f);
            const core::TitleFormat names(!pattern.empty() ? pattern : tracks.size() > 1 ? "%tracknumber%. %title%" : "%filename%");
            const std::string base = folder.empty() ? f.substr(0, f.rfind('/')) : folder;
            for (auto& t : tracks) {
                std::string out = std::filesystem::absolute(base + "/" + core::fileName(names, t, portable) + format.extension).lexically_normal();
                if (!taken.insert(out).second) throw audio::Error("two tracks would be written to " + out);
                work.push_back({std::move(t), std::move(out)});
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "error: %s\n", e.what());
            failed = 1;
        }
    }

    for (int s : {SIGINT, SIGTERM}) std::signal(s, [](int) { g_stop = true; });
    if (!jobs) jobs = std::max(1u, std::thread::hardware_concurrency());
    std::atomic<size_t> next{0};
    std::mutex mutex;
    size_t done = 0;
    std::vector<std::thread> threads;
    for (size_t i = 0; i < std::min(jobs, work.size()); ++i)
        threads.emplace_back([&] {
            for (size_t n; !g_stop && (n = next++) < work.size();) {
                std::string text, problems;
                try {
                    for (auto& w : convert::convert(work[n].track, work[n].out, settings, open, dsp.get(), &g_stop)) problems += "warning: " + work[n].out + ": " + w + "\n";
                    text = work[n].out;
                } catch (const std::exception& e) { problems = std::string("error: ") + e.what() + "\n"; }
                std::lock_guard lock(mutex);
                ++done;
                if (!text.empty()) std::printf("[%zu/%zu] %s\n", done, work.size(), text.c_str());
                else failed = 1;
                std::fputs(problems.c_str(), stderr);
                std::fflush(stdout);
            }
        });
    for (auto& t : threads) t.join();
    return failed || g_stop;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
