// NAME: say here which files it plays. This one: "TMPL", then rate and channels in 32 bits, then samples in 16.
#include "native.h"

#include <algorithm>
#include <cmath>
#include <fstream>

namespace lv::native {
namespace { // so that names here never meet those of other plugins

class Template : public audio::Source {
public:
    explicit Template(const audio::Track& track) : in_(track.path, std::ios::binary) {
        if (!in_) throw audio::Error("cannot open " + track.path);
        char name[4] = {};
        in_.read(name, 4);
        const uint32_t rate = number(4), channels = number(4);
        if (!in_ || std::string(name, 4) != "TMPL" || rate < 1000 || rate > 1000000 || !channels || channels > 8) throw audio::Error("not such a file: " + track.path);
        in_.seekg(0, std::ios::end);
        frames_ = (size_t(in_.tellg()) - kHeader) / (2 * channels);
        info_.format = {rate, channels, audio::defaultMask(channels), 16, false};
        info_.length = double(frames_) / rate;
        info_.canSeek = true;
        info_.codec = "Template";
        seek(0);
    }
    const audio::TrackInfo& info() const override { return info_; }
    bool read(audio::Block& out) override {
        const size_t n = std::min<size_t>(4096, frames_ - at_);
        if (!n) return false;
        out.format = info_.format;
        out.samples.resize(n * info_.format.channels);
        for (double& s : out.samples) s = double(int16_t(number(2))) / 32768;
        at_ += n;
        return true;
    }
    void seek(double seconds) override {
        at_ = size_t(std::clamp(std::round(seconds * info_.format.rate), 0.0, double(frames_)));
        in_.clear();
        in_.seekg(long(kHeader + at_ * 2 * info_.format.channels));
    }

private:
    static constexpr size_t kHeader = 12;
    uint32_t number(int bytes) {
        uint32_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= uint32_t(uint8_t(in_.get())) << (8 * i);
        return v;
    }
    std::ifstream in_;
    audio::TrackInfo info_;
    size_t frames_ = 0, at_ = 0;
};

} // namespace
} // namespace lv::native

LUVAR_DECODER(template) {
    return {
        .name = "Template",
        .about = "Plays files that nobody has.",
        .extensions = {"tmpl"},
        .open = [](const audio::Track& t) { return std::make_unique<Template>(t); },
    };
}
