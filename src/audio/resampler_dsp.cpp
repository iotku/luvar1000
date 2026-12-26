#include "resampler_dsp.h"

#include <algorithm>
#include <sstream>

namespace lv::audio {

static constexpr uint32_t kLeast = 8000, kMost = 768000;

uint32_t ResamplerSettings::wanted(uint32_t from) const {
    if (std::find(untouched.begin(), untouched.end(), from) != untouched.end()) return from;
    if (!times) return rate;
    return from <= kMost / times ? from * times : from;
}
// As words: a version, the rate, the multiple, the phase, and what is left alone
bridge::Bytes ResamplerSettings::preset() const {
    std::string s = "1 " + std::to_string(rate) + " " + std::to_string(times) + " " + std::to_string(int(phase));
    for (uint32_t r : untouched) s += " " + std::to_string(r);
    return {s.begin(), s.end()};
}
ResamplerSettings ResamplerSettings::from(const bridge::Bytes& preset) {
    std::istringstream in(std::string(preset.begin(), preset.end()));
    in.imbue(std::locale::classic());
    ResamplerSettings s;
    uint32_t version = 0, phase = 0;
    if (!(in >> version >> s.rate >> s.times >> phase) || version != 1 || s.rate < kLeast || s.rate > kMost || (s.times && s.times != 2 && s.times != 4) || phase > 2) return {};
    s.phase = Resampler::Phase(phase);
    for (uint32_t r; s.untouched.size() < 100 && in >> r;) s.untouched.push_back(r);
    return s;
}

void ResamplerDsp::set(const ResamplerSettings& settings) {
    std::lock_guard lock(mutex_);
    if (settings_ == settings) return;
    settings_ = settings;
    instead_.clear();
}
uint32_t ResamplerDsp::target(uint32_t rate) const {
    const uint32_t wanted = settings_.wanted(rate);
    const auto other = wanted == rate ? instead_.end() : instead_.find(wanted);
    return other == instead_.end() ? wanted : other->second;
}
bool ResamplerDsp::redirect(uint32_t from, uint32_t to) {
    std::lock_guard lock(mutex_);
    if (!from) { instead_.clear(); return false; }
    if (from == to || from != last_) return false; // it did not come from here
    for (auto& [wanted, other] : instead_) if (other == from) { other = to; return true; }
    instead_[from] = to;
    return true;
}

void ResamplerDsp::finish(std::vector<bridge::Chunk>& out) {
    if (!resampler_) return;
    if (Block b = resampler_->finish(); b.frames()) out.push_back({b.format.rate, b.format.channels, b.format.mask, std::move(b.samples)});
    resampler_.reset();
}
bridge::ProcessResult ResamplerDsp::process(const std::vector<bridge::Chunk>& in, uint32_t flags) {
    bridge::ProcessResult r;
    for (auto& chunk : in) {
        if (chunk.samples.empty()) continue;
        const Format format{chunk.rate, chunk.channels, chunk.channelMask, 0, false};
        uint32_t to;
        Resampler::Phase phase;
        {
            std::lock_guard lock(mutex_);
            to = target(chunk.rate);
            phase = settings_.phase;
            last_ = to == chunk.rate ? 0 : to;
        }
        if (resampler_ && (!in_.sameStream(format) || to != out_ || phase != phase_)) finish(r.chunks); // the old one's end comes first
        if (to == chunk.rate) { r.chunks.push_back(chunk); continue; }
        if (!resampler_) {
            resampler_ = std::make_unique<Resampler>(format, to, phase);
            in_ = format;
            out_ = to;
            phase_ = phase;
        }
        if (Block b = resampler_->process({format, chunk.samples}); b.frames()) r.chunks.push_back({b.format.rate, b.format.channels, b.format.mask, std::move(b.samples)});
    }
    if (flags & bridge::kFlush) finish(r.chunks); // not at the end of each track, as the next may join
    if (resampler_) r.latency = resampler_->delay();
    return r;
}
void ResamplerDsp::reset() { resampler_.reset(); }

} // namespace lv::audio
