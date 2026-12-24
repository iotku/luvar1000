// Loudness adjustment from the gain values stored in tags.
#pragma once
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace lv::audio {

using Fields = std::vector<std::pair<std::string, std::string>>; // lower-case names

struct ReplayGain {
    double trackGain = NAN, albumGain = NAN; // decibels
    double trackPeak = NAN, albumPeak = NAN; // linear; 1 is full scale
    void read(const Fields& tags);           // values found there replace ours
};

struct ReplayGainMode {
    enum class Use { Off, Track, Album } use = Use::Off; // each falls back to the other's values
    double preamp = 0;           // decibels, for files with gain values
    double preampWithout = 0;    // for files without
    bool preventClipping = true; // lower the gain where the stored peak would clip
    double scale(const ReplayGain& gain) const; // factor for the samples; exactly 1 changes nothing
};

} // namespace lv::audio
