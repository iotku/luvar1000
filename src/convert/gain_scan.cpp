#include "gain_scan.h"
#include "audio/cue.h"
#include "audio/loudness.h"
#include "core/text.h"
#include "core/titleformat.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace lv::convert {
namespace {

constexpr const char* kTags[] = {"replaygain_track_gain", "replaygain_track_peak", "replaygain_album_gain", "replaygain_album_peak", "r128_track_gain", "r128_album_gain"};

std::string number(const char* format, double v) {
    char text[64];
    std::snprintf(text, sizeof text, format, v);
    std::string s = text;
    std::replace(s.begin(), s.end(), ',', '.'); // whatever the locale
    return s;
}

} // namespace

std::vector<ScannedTrack> planScan(const std::vector<core::Track>& tracks, Albums albums) {
    static const core::TitleFormat key("%album artist%|%date%|%album%");
    std::vector<ScannedTrack> out;
    std::map<std::string, size_t> files, known; // albums
    for (auto& t : tracks) {
        if (const auto [at, added] = files.emplace(t.path, out.size()); !added) {
            const core::Track& other = out[at->second].track;
            if (other.subsong != t.subsong || other.start != t.start) out[at->second].error = "holds several tracks, which cannot have tags of their own";
            continue;
        }
        ScannedTrack s{t};
        if (!t.sheet.empty() || t.start > 0 || t.end > 0) s.error = "is a track of a cue sheet, which cannot have tags of its own";
        if (albums == Albums::One) s.album = 0;
        if (albums == Albums::ByTags && t.has("album")) s.album = known.emplace(core::lower(key(t)), known.size()).first->second;
        out.push_back(std::move(s));
    }
    return out;
}

bool scanGain(std::vector<ScannedTrack>& tracks, const Open& open, size_t threads, bool truePeak,
              const std::function<void(size_t, const ScannedTrack&)>& progress, const std::atomic<bool>* cancel) {
    if (!threads) threads = std::max(1u, std::thread::hardware_concurrency());
    std::vector<audio::Loudness> measured(tracks.size(), audio::Loudness(truePeak));
    std::atomic<size_t> next{0};
    std::mutex mutex;
    size_t done = 0;
    const auto stopped = [&] { return cancel && *cancel; };
    std::vector<std::thread> all;
    for (size_t i = 0; i < std::min(threads, tracks.size()); ++i)
        all.emplace_back([&] {
            for (size_t n; !stopped() && (n = next++) < tracks.size();) {
                ScannedTrack& t = tracks[n];
                try {
                    if (t.error.empty()) {
                        const audio::Track what{t.track.path, t.track.subsong, 0, 0, {}};
                        const auto source = open(what);
                        double seconds = 0;
                        for (audio::Block b; source->read(b); b = {}) {
                            if (stopped()) break;
                            seconds += b.seconds();
                            measured[n].add(b);
                        }
                        if (stopped()) break;
                        // Decoders skip damaged parts; see convert()
                        if (seconds < source->info().length * 0.99 - 0.5) throw audio::Error("is damaged or cut short: only " + core::formatTime(seconds) + " of " + core::formatTime(source->info().length) + " could be read");
                        if (measured[n].empty()) throw audio::Error("holds no audio");
                        t.gain.trackGain = audio::replayGain(audio::Loudness::of({&measured[n]}));
                        t.gain.trackPeak = measured[n].peak();
                    }
                } catch (const std::exception& e) { t.error = e.what(); }
                measured[n].finish(); // for the album
                std::lock_guard lock(mutex);
                ++done;
                if (progress) progress(done, t);
            }
        });
    for (auto& t : all) t.join();
    if (stopped()) return false;

    std::map<size_t, std::vector<size_t>> albums;
    for (size_t i = 0; i < tracks.size(); ++i) if (tracks[i].album != SIZE_MAX) albums[tracks[i].album].push_back(i);
    for (auto& [album, members] : albums) {
        if (std::any_of(members.begin(), members.end(), [&](size_t i) { return !tracks[i].error.empty(); })) continue;
        std::vector<const audio::Loudness*> parts;
        double peak = 0;
        for (const size_t i : members) { parts.push_back(&measured[i]); peak = std::max(peak, measured[i].peak()); }
        const double gain = audio::replayGain(audio::Loudness::of(parts));
        for (const size_t i : members) { tracks[i].gain.albumGain = gain; tracks[i].gain.albumPeak = peak; }
    }
    return true;
}

std::string gainText(double v) { return std::isnan(v) ? "" : number("%.2f dB", v == 0 ? 0 : v); }
std::string peakText(double v) { return std::isnan(v) ? "" : number("%.6f", v); }

library::TagChanges noGainTags() {
    library::TagChanges out;
    for (auto* name : kTags) out[name] = {};
    return out;
}
bool hasGain(const core::Track& t) { return std::any_of(std::begin(kTags), std::end(kTags), [&](auto* name) { return t.has(name); }); }

bool isGainTag(const std::string& name) { return std::find(std::begin(kTags), std::end(kTags), name) != std::end(kTags); }
bool holdsPeaks(const core::Track& t) { return t.information("codec") != "OPUS"; }

library::TagChanges gainChanges(const core::Track& t, const audio::ReplayGain& before, const audio::ReplayGain& now) {
    library::TagChanges out;
    const bool opus = !holdsPeaks(t);
    // Opus: in 1/256 dB, towards -23 LUFS; see ReplayGain::read()
    const auto r128 = [](double gain) { return std::to_string(std::clamp(std::lround((gain - 5) * 256), -32768L, 32767L)); };
    const auto put = [&](const std::string& kind, double gain, double gainBefore, double peak, double peakBefore) {
        const std::vector<std::string> none;
        if (gainText(gain) != gainText(gainBefore)) {
            out["r128_" + kind + "_gain"] = opus && !std::isnan(gain) ? std::vector{r128(gain)} : none;
            out["replaygain_" + kind + "_gain"] = opus || std::isnan(gain) ? none : std::vector{gainText(gain)};
        }
        if (peakText(peak) != peakText(peakBefore)) out["replaygain_" + kind + "_peak"] = opus || std::isnan(peak) ? none : std::vector{peakText(peak)};
    };
    put("track", now.trackGain, before.trackGain, now.trackPeak, before.trackPeak);
    put("album", now.albumGain, before.albumGain, now.albumPeak, before.albumPeak);
    return out;
}
library::TagChanges gainTags(const ScannedTrack& t) { return gainChanges(t.track, {}, t.gain); }

} // namespace lv::convert
