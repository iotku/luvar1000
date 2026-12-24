#include "replaygain.h"

#include <algorithm>
#include <charconv>

namespace lv::audio {
namespace {

double number(std::string s) { // "-6.5 dB", whatever the locale
    std::replace(s.begin(), s.end(), ',', '.');
    const size_t at = s.find_first_not_of(" \t+");
    double v = NAN;
    if (at != std::string::npos) std::from_chars(s.data() + at, s.data() + s.size(), v);
    return std::isfinite(v) ? v : NAN;
}

} // namespace

void ReplayGain::read(const Fields& tags) {
    for (auto& [name, text] : tags) {
        double* to = name == "replaygain_track_gain" || name == "r128_track_gain" ? &trackGain
                   : name == "replaygain_album_gain" || name == "r128_album_gain" ? &albumGain
                   : name == "replaygain_track_peak" ? &trackPeak
                   : name == "replaygain_album_peak" ? &albumPeak : nullptr;
        if (!to) continue;
        double v = number(text);
        // Opus stores 1/256 dB towards -23 LUFS; ReplayGain aims 5 dB higher.
        if (name[1] == '1') v = v / 256 + 5;
        if (!std::isnan(v)) *to = v;
    }
}

double ReplayGainMode::scale(const ReplayGain& g) const {
    if (use == Use::Off) return 1;
    const auto choose = [this](double track, double album) {
        const double first = use == Use::Track ? track : album;
        return std::isnan(first) ? (use == Use::Track ? album : track) : first;
    };
    const double gain = choose(g.trackGain, g.albumGain), peak = choose(g.trackPeak, g.albumPeak);
    const double decibels = std::isnan(gain) ? preampWithout : gain + preamp;
    double scale = decibels == 0 ? 1 : std::pow(10, decibels / 20);
    if (preventClipping && peak * scale > 1) scale = 1 / peak; // false if the peak is unknown
    return scale;
}

} // namespace lv::audio
