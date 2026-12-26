#include "resampler.h"

#include <soxr.h>

#include <algorithm>

namespace lv::audio {

Resampler::Resampler(const Format& in, uint32_t rate, Phase phase) : in_(in), rate_(rate), phase_(phase) { reset(); }
Resampler::~Resampler() { soxr_delete(soxr_); }

void Resampler::reset() {
    soxr_delete(soxr_);
    soxr_error_t error = nullptr;
    const auto io = soxr_io_spec(SOXR_FLOAT64_I, SOXR_FLOAT64_I);
    const auto quality = soxr_quality_spec(SOXR_VHQ | (phase_ == Phase::Linear ? SOXR_LINEAR_PHASE : phase_ == Phase::Minimum ? SOXR_MINIMUM_PHASE : SOXR_INTERMEDIATE_PHASE), 0);
    const auto runtime = soxr_runtime_spec(1);
    soxr_ = soxr_create(in_.rate, rate_, in_.channels, &error, &io, &quality, &runtime);
    if (error) throw Error(std::string("cannot resample: ") + error);
}

Block Resampler::run(const double* in, size_t frames) {
    Block out{{rate_, in_.channels, in_.mask, 0, false}, {}};
    std::vector<double> part(4096 * in_.channels);
    for (;;) {
        size_t used = 0, made = 0;
        if (soxr_error_t e = soxr_process(soxr_, in, frames, &used, part.data(), 4096, &made)) throw Error(std::string("cannot resample: ") + e);
        out.samples.insert(out.samples.end(), part.begin(), part.begin() + long(made * in_.channels));
        if (in) { in += used * in_.channels; frames -= used; }
        if (!frames && made < 4096) return out;
    }
}

Block Resampler::process(const Block& in) { return in.frames() ? run(in.samples.data(), in.frames()) : Block{}; }
Block Resampler::finish() {
    Block out = run(nullptr, 0);
    reset();
    return out;
}
double Resampler::delay() const { return std::max(0.0, soxr_delay(soxr_)) / rate_; }

uint32_t closestRate(uint32_t wanted, const std::vector<uint32_t>& supported) {
    uint32_t multiple = 0, divisor = 0, higher = 0, highest = 0;
    for (uint32_t r : supported) {
        if (!r) continue;
        if (r % wanted == 0 && (!multiple || r < multiple)) multiple = r;
        if (wanted % r == 0 && r >= 44100) divisor = std::max(divisor, r);
        if (r > wanted && (!higher || r < higher)) higher = r;
        highest = std::max(highest, r);
    }
    return multiple ? multiple : divisor ? divisor : higher ? higher : highest;
}

} // namespace lv::audio
