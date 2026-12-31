// Decodes whole files for nothing but to see whether that works, and how fast it is.
#pragma once
#include "converter.h"

namespace lv::convert {

struct Decoded {
    core::Track track;     // the first one of its file
    std::string error{};   // what is wrong with it; empty: nothing was found
    double length = 0;     // seconds of audio
    double worked = 0;     // seconds that it took
};

// strict: looks at checksums as well, and counts damaged parts, which are skipped when playing. Each track of a file that a decoder
// divides is read once, and a file with a cue sheet once for all. threads: 0 for one per core. progress comes from other threads, one
// call at a time. Fewer than there are if it was cancelled.
std::vector<Decoded> decodeAll(const std::vector<core::Track>& tracks, const Open& open, bool strict, size_t threads,
                               const std::function<void(size_t done, size_t all, const Decoded& last)>& progress, const std::atomic<bool>* cancel);

// Throws audio::Error if much less could be read than there should be
void checkLength(double seconds, double length, const std::string& before = {});

} // namespace lv::convert
