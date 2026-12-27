// Measures tracks for ReplayGain, and puts the result into tags.
#pragma once
#include "converter.h"
#include "library/tag_file.h"

namespace lv::convert {

struct ScannedTrack {
    core::Track track;
    size_t album = SIZE_MAX;    // tracks with the same number are one album; SIZE_MAX: none
    audio::ReplayGain gain{};   // the result
    std::string error{};        // why there is none
};

// One entry for each file. Several tracks in one file, as with cue sheets, cannot have tags of their own: they get an error.
enum class Albums { None, One, ByTags };
std::vector<ScannedTrack> planScan(const std::vector<core::Track>& tracks, Albums albums);

// truePeak: see Loudness. progress comes from other threads, one call at a time. An album gets no gain if one of its tracks fails.
// False if it was cancelled.
bool scanGain(std::vector<ScannedTrack>& tracks, const Open& open, size_t threads, bool truePeak,
              const std::function<void(size_t done, const ScannedTrack& last)>& progress, const std::atomic<bool>* cancel);

// What to write into the file; album values there stay if there are no new ones. Opus has fields of its own, and none for peaks.
library::TagChanges gainTags(const ScannedTrack& scanned);
library::TagChanges gainChanges(const core::Track& track, const audio::ReplayGain& before, const audio::ReplayGain& now); // only what differs; without a number: removed
library::TagChanges noGainTags(); // removes them all
bool isGainTag(const std::string& name); // lower-case
bool holdsPeaks(const core::Track& track);
bool hasGain(const core::Track& track);
std::string gainText(double decibels); // "-6.50 dB", empty if there is none
std::string peakText(double peak);

} // namespace lv::convert
