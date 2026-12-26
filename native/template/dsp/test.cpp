#include "check.h"

namespace lv::native {

DspPlugin dsp_template();

void ownTests() {
    const auto p = dsp_template();
    Settings s(p.settings);
    const Samples in = noise(1000);
    CHECK(run(*p.make(s), in, 44100, 2) == in); // nothing to do: not a bit changes
    s.set(p.settings[0], -20);
    CHECK(std::abs(loudness(run(*p.make(s), in, 44100, 2)) - loudness(in) + 20) < 1e-9);
}

} // namespace lv::native
