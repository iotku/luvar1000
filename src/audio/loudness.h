// How loud audio is, as ITU-R BS.1770-4 measures it: the basis of ReplayGain 2.0.
#pragma once
#include "source.h"

namespace lv::audio {

class Loudness {
public:
    void add(const Block& block);        // the next of a track; throws Error if the format changes, or is DoP
    double peak() const { return peak_; } // the highest sample; 1 is full scale
    bool empty() const { return !frames_; }
    // Of one or several tracks together, in LUFS; NAN if they are silent.
    static double of(const std::vector<const Loudness*>& tracks);

private:
    struct Channel { double weight, shelf[2], high[2]; }; // with what the two filters remember
    Format format_;
    std::vector<Channel> channels_;
    double shelf_[5]{}, high_[5]{}; // b0 b1 b2 a1 a2
    size_t step_ = 0, inStep_ = 0, frames_ = 0;
    double sum_ = 0, total_ = 0, peak_ = 0;
    std::vector<double> steps_; // the mean square of each 100 ms
    std::vector<double> windows() const; // of 400 ms, which start every 100 ms
};

// The gain that brings audio to ReplayGain's -18 LUFS, in decibels. Silence stays as it is.
double replayGain(double lufs);

} // namespace lv::audio
