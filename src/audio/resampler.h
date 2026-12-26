// High-quality rate conversion, for devices that do not support a file's rate.
#pragma once
#include "source.h"

struct soxr;

namespace lv::audio {

class Resampler {
public:
    enum class Phase { Linear, Intermediate, Minimum };
    Resampler(const Format& in, uint32_t rate, Phase phase = Phase::Linear);
    ~Resampler();
    Resampler(const Resampler&) = delete;
    Resampler& operator=(const Resampler&) = delete;

    Block process(const Block& in); // may return nothing until enough has arrived
    Block finish();                 // what is left; then ready for new audio
    void reset();                   // forgets everything given so far
    double delay() const;           // seconds held back

private:
    Block run(const double* in, size_t frames);
    const Format in_;
    const uint32_t rate_;
    const Phase phase_;
    soxr* soxr_ = nullptr;
};

// The best rate among those the device supports: a multiple, then a divisor, then the next higher.
// 0 if there are none.
uint32_t closestRate(uint32_t wanted, const std::vector<uint32_t>& supported);

} // namespace lv::audio
