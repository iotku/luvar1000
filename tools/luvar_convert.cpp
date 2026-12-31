// Converts files from the command line.
#include "convert/batch.h"
#include "library/library.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <mutex>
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
                 "      --encoder COMMAND instead of a format: a program and its options, with %%d for the new file, and %%s for a WAV\n"
                 "                        file to read if it does not read that from its standard input. Needs --extension\n"
                 "      --extension NAME  of the files that --encoder makes\n"
                 "      --official        by the program of the format's own authors instead of FFmpeg, with the same settings:\n"
                 "                        lame, flac, wavpack, opusenc or oggenc, which has to be installed\n"
                 "  -o, --output FOLDER   default: beside each file\n"
                 "  -p, --pattern FORMAT  title formatting for the names; / makes folders\n"
                 "      --join WHICH      all: one file from everything; name: one from the tracks that get the same name.\n"
                 "                        Joined files have a cue sheet in their tags\n"
                 "      --portable        no characters in names that Windows does not allow\n"
                 "      --bits N          lossless formats: 16, 24 or 32; default: as the source. With --encoder, the most that it takes\n"
                 "      --bitrate K       lossy formats, in kbit/s\n"
                 "      --quality Q       the encoder's own scale; for flac the compression level, 0 to 8, default 8;\n"
                 "                        for mp3 LAME's V, 0 (best, the default) to 9\n"
                 "      --rate HZ         convert the sample rate\n"
                 "      --replaygain MODE track or album: apply the gain stored in the tags\n"
                 "      --preamp DB       with --replaygain\n"
                 "      --overwrite       replace existing files; never the originals\n"
                 "  -j, --jobs N          files at once; default: one per processor, but no more than 8 with --dsp\n"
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
    auto join = convert::Join::None;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&]() -> std::string { if (++i >= argc) usage(2); return argv[i]; };
        if (a == "-h" || a == "--help") usage(0);
        else if (a == "-f" || a == "--format") settings.encoding.format = value();
        else if (a == "--encoder") { settings.encoding.format = convert::kCustom; settings.encoding.command = value(); }
        else if (a == "--official") settings.encoding.official = true;
        else if (a == "--extension") settings.encoding.extension = value();
        else if (a == "-o" || a == "--output") folder = value();
        else if (a == "-p" || a == "--pattern") pattern = value();
        else if (a == "--portable") portable = true;
        else if (a == "--join") {
            const std::string which = value();
            if (which != "all" && which != "name") usage(2);
            join = which == "all" ? convert::Join::All : convert::Join::SameName;
        }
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
    convert::extension(settings.encoding); // throws if there is no such format
    if (settings.encoding.format != convert::kCustom) convert::byProgram(settings.encoding); // or no program for it
    if ((!decoders.empty() || !dsps.empty()) && worker.empty()) throw audio::Error("--decoder and --dsp need --worker");
    bridge::WorkerOptions options;
    for (size_t at = 0; at < worker.size();) {
        const size_t end = std::min(worker.find(' ', at), worker.size());
        if (end > at) options.command.push_back(worker.substr(at, end - at));
        at = end + 1;
    }
    audio::ComponentDecoders components(options, decoders);
    const convert::Open open = [&](const audio::Track& t) { return components.handles(t.path) ? components.open(t, false) : audio::openNative(t); };
    convert::Dsps chains; // if a worker dies, conversion fails rather than go on without it
    if (!dsps.empty()) {
        auto dsp = std::make_shared<std::unique_ptr<bridge::WorkerClient>>(std::make_unique<bridge::WorkerClient>(options)); // the first one
        std::vector<bridge::Stage> stages;
        for (auto& spec : dsps) {
            const size_t hash = spec.rfind('#');
            const size_t n = hash == std::string::npos ? 0 : size_t(std::atol(spec.c_str() + hash + 1));
            const std::string path = bridge::toWinePath(absolute(spec.substr(0, hash)));
            auto list = (*dsp)->listDsps(path);
            if (n >= list.size()) throw audio::Error(spec + ": no such DSP");
            stages.push_back({path, list[n].defaultPreset});
        }
        chains.most = convert::kWorkers;
        chains.make = [dsp, stages, options] {
            auto next = *dsp ? std::move(*dsp) : std::make_unique<bridge::WorkerClient>(options);
            next->setChain(stages);
            return next;
        };
    }

    std::vector<convert::Job> work;
    std::set<std::string> taken;
    std::vector<core::Track> together;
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
            if (join != convert::Join::None) together.insert(together.end(), tracks.begin(), tracks.end());
            else for (auto& j : convert::plan(tracks, folder, pattern, settings.encoding, portable)) {
                if (!taken.insert(j.out).second) throw audio::Error("two tracks would be written to " + j.out);
                work.push_back(std::move(j));
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "error: %s\n", e.what());
            failed = 1;
        }
    }
    if (failed && join != convert::Join::None) return 1; // rather than leave one out
    if (join != convert::Join::None) work = convert::plan(together, folder, pattern, settings.encoding, portable, join);

    for (int s : {SIGINT, SIGTERM}) std::signal(s, [](int) { g_stop = true; });
    // In a terminal, the last line tells how it goes
    convert::Activity activity;
    const bool live = isatty(2);
    std::mutex output;
    std::atomic<bool> ended{false};
    const auto status = [&] {
        const auto now = activity.now();
        const std::string speed = convert::speedText(now.speed());
        if (now.length > 0 && !speed.empty()) std::fprintf(stderr, "\r\x1b[K%d%%, %s, %s left", int(now.done / now.length * 100), speed.c_str(), core::formatTime(now.left()).c_str());
        std::fflush(stderr);
    };
    std::thread line;
    if (live) line = std::thread([&] { while (!ended) { { std::lock_guard lock(output); status(); } std::this_thread::sleep_for(std::chrono::milliseconds(250)); } });
    const bool good = convert::run(work, settings, open, chains, jobs, [&](const convert::Progress& p) {
        if (!p.written) return;
        std::lock_guard lock(output);
        if (live) std::fputs("\r\x1b[K", stderr);
        for (auto& w : p.warnings) std::fprintf(stderr, "warning: %s: %s\n", p.file.c_str(), w.c_str());
        if (p.error.empty()) std::printf("[%zu/%zu] %s\n", p.done, p.total, p.file.c_str());
        else std::fprintf(stderr, "error: %s\n", p.error.c_str());
        std::fflush(stdout);
    }, &g_stop, &activity);
    ended = true;
    if (line.joinable()) line.join();
    if (live) {
        const auto all = activity.now();
        const std::string speed = convert::speedText(all.speed());
        std::fprintf(stderr, "\r\x1b[K%s", speed.empty() ? "" : (core::formatTime(all.worked) + " of sound in " + core::formatTime(all.seconds) + ", " + speed + "\n").c_str());
    }
    return failed || !good;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
