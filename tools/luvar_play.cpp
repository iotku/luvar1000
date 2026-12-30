// Plays files from the command line.
#include "audio/cue.h"
#include "audio/player.h"
#include "bridge/chain_host.h"

#include <cerrno>
#include <chrono>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

using namespace lv;
using namespace lv::audio;

namespace {

volatile std::sig_atomic_t g_stop = 0;

[[noreturn]] void usage(int code) {
    std::fputs("usage: luvar-play [options] FILE...\n"
               "Files may be audio, web addresses such as those of radio stations, or cue sheets (.cue or in a file's tags).\n"
               "  -d, --device NAME     where to play; a hw: name gives bit-perfect output.\n"
               "  --fade MS             fade at pausing, seeking, skipping and quitting\n"
               "  --exclusive           keep other programs off the device while playing, if PipeWire agrees\n"
               "  --bits N              send no more than 16, 24 or 32 bits to an ALSA device\n"
               "  --buffer N            samples per PipeWire cycle, -1 to leave that to PipeWire\n"
               "                        Also: pipewire, pipewire:SINK, jack, or any ALSA name\n"
               "  -l, --list-devices    show the devices\n"
               "      --start SECONDS   start position in the first file\n"
               "      --track N         play track N (from 1) of files that hold several\n"
               "      --gain DB         change the volume; 0 leaves samples untouched\n"
               "      --replaygain MODE track or album: even out loudness, using the files' tags\n"
               "      --preamp DB       with --replaygain, added to the files' values\n"
               "      --worker COMMAND  Windows component worker, such as \"wine luvar-worker64.exe\"\n"
               "      --decoder DLL     decoder component; may be repeated\n"
               "      --dsp DLL[#N]     DSP component; may be repeated\n"
               "      --proxy SERVER:PORT  for web addresses; none to use none\n"
               "      --any-certificate trust each https server\n"
               "      --dsd             keep DSD, for a DAC that supports it: raw if it takes that, else as DoP\n"
               "      --dop             keep DSD, always as DoP\n"
               "Keys: space pause, left/right seek 10 s, +/- volume, n next, p previous, q quit\n", code ? stderr : stdout);
    std::exit(code);
}

std::string absolute(const std::string& path) {
    char full[PATH_MAX];
    return realpath(path.c_str(), full) ? full : path;
}

std::string clock(double s) {
    char text[32];
    const int t = int(s);
    std::snprintf(text, sizeof text, "%d:%02d", t / 60, t % 60);
    return text;
}

// "flac, 16-bit 44.1 kHz"
std::string describe(const TrackInfo& i) {
    const Format& f = i.format;
    std::string text = i.codec.empty() ? "" : i.codec + ", ";
    if (f.dop) return text + "DSD" + std::to_string(f.rate * 16 / 44100);
    if (f.bits) text += std::to_string(f.bits) + "-bit ";
    text += rateName(f.rate);
    return f.channels == 2 ? text : text + ", " + std::to_string(f.channels) + (f.channels == 1 ? " channel" : " channels");
}

std::string tag(const TrackInfo& i, const char* name) {
    for (auto& [k, v] : i.tags) if (k == name) return v;
    return "";
}

// Single key presses while the terminal is ours; restores it on exit.
class Keys {
    termios old_{};
    bool on_ = false;

public:
    Keys() {
        // A background job is stopped if it touches the terminal settings.
        if (!isatty(0) || tcgetpgrp(0) != getpgrp() || tcgetattr(0, &old_)) return;
        termios raw = old_;
        raw.c_lflag &= ~tcflag_t(ICANON | ECHO);
        on_ = tcsetattr(0, TCSANOW, &raw) == 0;
    }
    ~Keys() { if (on_) tcsetattr(0, TCSANOW, &old_); }
    int next(int milliseconds) { // 0 if none; arrows are 'L' and 'R'
        if (!on_) { usleep(useconds_t(milliseconds) * 1000); return 0; }
        pollfd p{0, POLLIN, 0};
        char c[8] = {};
        if (poll(&p, 1, milliseconds) <= 0) return 0;
        if (const auto n = ::read(0, c, sizeof c); n <= 0) { // the terminal is gone, which would never wait again
            if (n == 0 || errno != EINTR) { tcsetattr(0, TCSANOW, &old_); on_ = false; }
            return 0;
        }
        if (c[0] == 27) return c[2] == 'C' ? 'R' : c[2] == 'D' ? 'L' : 0;
        return c[0];
    }
};

} // namespace

int main(int argc, char** argv) try {
    std::string device, worker;
    std::vector<std::string> decoders, dsps;
    std::vector<Track> queue;
    std::vector<std::string> files;
    ReplayGainMode replayGain;
    double start = 0, gain = 0, fade = 0;
    long subsong = 0;
    int buffer = 0;
    uint32_t bits = 0;
    bool exclusive = false;
    bool dsd = false, dop = false;
    Network network;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&]() -> std::string { if (++i >= argc) usage(2); return argv[i]; };
        if (a == "-h" || a == "--help") usage(0);
        else if (a == "-l" || a == "--list-devices") {
            for (auto& d : listDevices()) std::printf("%-40s %s\n", d.name.c_str(), d.description.c_str());
            return 0;
        }
        else if (a == "-d" || a == "--device") device = value();
        else if (a == "--exclusive") exclusive = true;
        else if (a == "--bits") bits = uint32_t(std::atoi(value().c_str()));
        else if (a == "--buffer") buffer = std::atoi(value().c_str());
        else if (a == "--proxy") { network.proxy = value(); if (network.proxy == "none") network.proxy = ""; }
        else if (a == "--any-certificate") network.checkCertificates = false;
        else if (a == "--start") start = std::atof(value().c_str());
        else if (a == "--track") subsong = std::max(1L, std::atol(value().c_str()));
        else if (a == "--fade") fade = std::max(0.0, std::atof(value().c_str()) / 1000);
        else if (a == "--gain") gain = std::atof(value().c_str());
        else if (a == "--replaygain") {
            const std::string m = value();
            if (m != "track" && m != "album") usage(2);
            replayGain.use = m == "track" ? ReplayGainMode::Use::Track : ReplayGainMode::Use::Album;
        }
        else if (a == "--preamp") replayGain.preamp = std::atof(value().c_str());
        else if (a == "--worker") worker = value();
        else if (a == "--decoder") decoders.push_back(absolute(value()));
        else if (a == "--dsp") dsps.push_back(value());
        else if (a == "--dsd") dsd = true;
        else if (a == "--dop") dsd = dop = true;
        else if (a.size() > 1 && a[0] == '-') usage(2);
        else files.push_back(absolute(a));
    }
    if (files.empty()) usage(2);
    setNetwork(network);
    for (auto& f : files) {
        auto tracks = cueTracks(f);
        if (tracks.empty()) queue.push_back({f, uint32_t(std::max(1L, subsong) - 1)});
        else if (!subsong) queue.insert(queue.end(), tracks.begin(), tracks.end());
        else if (size_t(subsong) <= tracks.size()) queue.push_back(tracks[size_t(subsong) - 1]);
        else throw Error(f + ": has only " + std::to_string(tracks.size()) + " tracks");
    }
    if ((!decoders.empty() || !dsps.empty()) && worker.empty()) throw Error("--decoder and --dsp need --worker");

    bridge::WorkerOptions options;
    for (size_t at = 0; at < worker.size();) {
        const size_t end = std::min(worker.find(' ', at), worker.size());
        if (end > at) options.command.push_back(worker.substr(at, end - at));
        at = end + 1;
    }
    // Decoders and DSPs get a process each, so a crash in one does not stop the other.
    ComponentDecoders components(options, decoders);
    std::shared_ptr<bridge::ChainHost> chain;
    if (!dsps.empty()) {
        std::puts("starting the DSP worker...");
        std::vector<bridge::Stage> stages;
        bridge::WorkerClient probe(options);
        for (auto& spec : dsps) {
            const size_t hash = spec.rfind('#');
            const size_t n = hash == std::string::npos ? 0 : size_t(std::atol(spec.c_str() + hash + 1));
            const std::string path = bridge::toWinePath(absolute(spec.substr(0, hash)));
            auto list = probe.listDsps(path);
            if (n >= list.size()) throw Error(spec + ": no such DSP");
            stages.push_back({path, list[n].defaultPreset});
        }
        chain = std::make_shared<bridge::ChainHost>(options, stages);
    }

    Player player([&](Track t) {
                      t.dsd = dsd && !t.pcm;
                      return components.handles(t.path) ? components.open(t, t.dsd) : openNative(t);
                  },
                  openOutput(device, buffer, exclusive, bits, dop), chain);
    player.setGain(gain);
    player.setReplayGain(replayGain);
    player.setFades({{fade, fade}, {fade, fade}, {fade, fade}, {}});
    for (int s : {SIGINT, SIGTERM}) std::signal(s, [](int) { g_stop = 1; });

    Keys keys;
    player.play(queue, 0, start);
    size_t shown = SIZE_MAX, errors = 0;
    std::string output, lost;
    std::shared_ptr<const Fields> song;
    const bool terminal = isatty(1);
    for (;;) {
        const int key = keys.next(200);
        auto s = player.status();
        if (g_stop || key == 'q') {
            player.stop();
            if (fade > 0) std::this_thread::sleep_for(std::chrono::duration<double>(fade + 0.3)); // while it is heard
            break;
        }
        if (key == ' ') player.pause(s.state == Player::State::Playing);
        if (key == 'L' || key == 'R') player.seek(s.position + (key == 'R' ? 10 : -10));
        if (key == '+' || key == '-') player.setGain(gain = std::min(0.0, gain + (key == '+' ? 3 : -3)));
        if (key == 'n') player.skipTo(s.track + 1);
        if (key == 'p') player.skipTo(s.position > 3 || !s.track ? s.track : s.track - 1);

        const char* clear = terminal ? "\r\033[K" : "";
        for (; errors < s.errors.size(); ++errors) std::fprintf(stderr, "%serror: %s\n", clear, s.errors[errors].c_str());
        if (!s.outputError.empty()) {
            std::fprintf(stderr, "%serror: %s\n", clear, s.outputError.c_str());
            player.stop();
            ++errors;
            break;
        }
        if (s.state == Player::State::Stopped) break;
        if (s.info.format.rate && s.track != shown) {
            shown = s.track;
            const std::string title = tag(s.info, "title"), artist = tag(s.info, "artist");
            const std::string& path = queue[s.track].path;
            std::printf("%s[%zu/%zu] %s%s%s\n", clear, s.track + 1, queue.size(), artist.c_str(), artist.empty() ? "" : " - ",
                        title.empty() ? path.substr(path.rfind('/') + 1).c_str() : title.c_str());
        }
        const std::string now = s.output.empty() ? "" : describe(s.info) + " → " + s.output + (s.bitPerfect ? ", bit-perfect" : ", not bit-perfect: " + s.why);
        if (s.song != song) {
            song = s.song;
            std::string line;
            if (song) for (auto& [name, value] : *song) if (name == "artist" || name == "title") line += (line.empty() ? "" : " - ") + value;
            if (!line.empty()) std::printf("%s  now: %s\n", clear, line.c_str());
        }
        if (s.lost != lost) { lost = s.lost; std::printf("%s  %s\n", clear, lost.empty() ? "connected again" : ("connection lost, trying again: " + lost).c_str()); }
        if (now != output) { output = now; std::printf("%s  %s\n", clear, now.c_str()); }
        if (terminal) std::printf("%s  %s / %s%s%s", clear, clock(s.position).c_str(), clock(s.info.length).c_str(),
                                  s.state == Player::State::Paused ? "  paused" : s.buffering ? "  buffering" : "",
                                  s.underruns ? ("  dropouts: " + std::to_string(s.underruns)).c_str() : "");
        std::fflush(stdout);
    }
    if (terminal) std::puts("");
    return errors ? 1 : 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
