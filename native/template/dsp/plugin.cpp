// NAME: say here what it does.
#include "native.h"

#include <atomic>
#include <cmath>

namespace lv::native {
namespace { // so that names here never meet those of other plugins

class Template : public Dsp {
public:
    explicit Template(const Settings& s) { set(s); }
    void set(const Settings& s) override { gain_ = std::pow(10, s.number("gain") / 20); } // another thread calls it
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t) override {
        bridge::ProcessResult r{0, in}; // nothing is held back, so there is no latency
        const double gain = gain_;
        for (auto& c : r.chunks) for (double& s : c.samples) s *= gain;
        return r;
    }
    void reset() override {} // forget audio that was held back

private:
    std::atomic<double> gain_{1};
};

} // namespace
} // namespace lv::native

LUVAR_DSP(template) {
    return {
        .name = "Template",
        .about = "Changes the volume.",
        .settings = {Setting::number("gain", "Gain", 0, -20, 20, 0.5, " dB")},
        .make = [](const Settings& s) { return std::make_unique<Template>(s); },
    };
}
