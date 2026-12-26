#include "standard_dsps.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace lv::audio {

static constexpr double kHalfPi = 1.57079632679489661923;

// Presets are words: a version, then the values
static bridge::Bytes words(std::initializer_list<int64_t> values) {
    std::string s = "1";
    for (auto v : values) s += " " + std::to_string(v);
    return {s.begin(), s.end()};
}
static bool read(const bridge::Bytes& preset, std::initializer_list<int64_t*> values) {
    std::istringstream in(std::string(preset.begin(), preset.end()));
    in.imbue(std::locale::classic());
    int version = 0;
    if (!(in >> version) || version != 1) return false;
    for (auto* v : values) if (!(in >> *v)) return false;
    return true;
}

// Channels

template <class Mix> static void remix(bridge::Chunk& c, uint32_t channels, uint32_t mask, Mix mix) {
    std::vector<double> out(c.frames() * channels);
    for (size_t i = 0; i < c.frames(); ++i) mix(&c.samples[i * c.channels], &out[i * channels]);
    c.samples = std::move(out);
    c.channels = channels;
    c.channelMask = mask;
}
void monoToStereo(bridge::Chunk& c) {
    if (c.channels == 1) remix(c, 2, 0x3, [](const double* in, double* out) { out[0] = out[1] = in[0]; });
}
void stereoToMono(bridge::Chunk& c) {
    if (c.channels == 2) remix(c, 1, 0x4, [](const double* in, double* out) { out[0] = (in[0] + in[1]) / 2; });
}
void stereoToFour(bridge::Chunk& c) {
    if (c.channels == 2) remix(c, 4, 0x33, [](const double* in, double* out) { out[0] = out[2] = in[0]; out[1] = out[3] = in[1]; });
}
void swapStereo(bridge::Chunk& c) {
    if (c.channels == 2) for (size_t i = 0; i + 1 < c.samples.size(); i += 2) std::swap(c.samples[i], c.samples[i + 1]);
}
void surroundToStereo(bridge::Chunk& c) {
    if (c.channels <= 2) return;
    constexpr double kLess = 0.70710678118654752440; // -3 dB
    constexpr uint32_t kFrontLeft = 0x1, kFrontRight = 0x2, kBass = 0x8, kLeft = 0x10 | 0x200 | 0x1000 | 0x8000, kRight = 0x20 | 0x400 | 0x4000 | 0x20000, kInnerLeft = 0x40, kInnerRight = 0x80;
    const uint32_t mask = c.channelMask ? c.channelMask : defaultMask(c.channels);
    std::vector<std::pair<double, double>> weights;
    double left = 0, right = 0;
    for (uint32_t bit = 1; bit && weights.size() < c.channels; bit <<= 1) {
        if (!(mask & bit)) continue;
        std::pair<double, double> w{0.5, 0.5}; // in the middle behind, or above
        if (bit == 0x4) w = {kLess, kLess};
        else if (bit == kBass) w = {0, 0}; // as usual: small speakers would only distort
        else if (bit == kFrontLeft) w = {1, 0};
        else if (bit == kFrontRight) w = {0, 1};
        else if (bit & (kLeft | kInnerLeft)) w = {kLess, 0};
        else if (bit & (kRight | kInnerRight)) w = {0, kLess};
        weights.push_back(w);
        left += w.first;
        right += w.second;
    }
    for (; weights.size() < c.channels; left += 0.5, right += 0.5) weights.emplace_back(0.5, 0.5); // who knows where
    const double most = std::max({left, right, 1.0});
    remix(c, 2, 0x3, [&](const double* in, double* out) {
        for (size_t k = 0; k < weights.size(); ++k) { out[0] += in[k] * weights[k].first / most; out[1] += in[k] * weights[k].second / most; }
    });
}

// Limiters

void softLimit(bridge::Chunk& c) {
    for (double& s : c.samples) if (const double a = std::abs(s); a > 0.5) s = std::copysign(0.5 + 0.5 * std::tanh((a - 0.5) / 0.5), s);
}

void Limiter::start(const Format& format) {
    reset();
    format_ = format;
    window_ = std::max<size_t>(1, format.rate / 200); // 5 ms
    late_.assign(window_ * format.channels, 0);
    gains_.assign(window_, 1);
    sum_ = double(window_);
    back_ = 1 - std::exp(-1 / (0.1 * format.rate));
}
void Limiter::reset() {
    format_ = {};
    window_ = count_ = reduced_ = 0;
    least_.clear();
    gain_ = 1;
}
// The gain is an average over the window of the least gains that are needed in it. So it moves smoothly, and is as low
// as a peak needs when that peak comes out.
void Limiter::push(const double* frame, std::vector<double>& out) {
    double peak = 0;
    if (frame) for (uint32_t k = 0; k < format_.channels; ++k) peak = std::max(peak, std::abs(frame[k]));
    const double needed = peak > 1 ? 1 / peak : 1;
    while (!least_.empty() && least_.back().second >= needed) least_.pop_back();
    least_.emplace_back(count_, needed);
    if (least_.front().first + window_ <= count_) least_.pop_front();
    gain_ += (1 - gain_) * back_;
    if (gain_ > 0.99999) gain_ = 1;
    gain_ = std::min(gain_, least_.front().second);

    const size_t at = count_ % window_, first = (count_ + 1) % window_; // of the rings: the newest, and the oldest once it is in
    double& old = gains_[at];
    reduced_ = reduced_ + (gain_ < 1) - (old < 1);
    sum_ = reduced_ ? sum_ + gain_ - old : double(window_);
    old = gain_;
    for (uint32_t k = 0; k < format_.channels; ++k) late_[at * format_.channels + k] = frame ? frame[k] : 0;
    if (++count_ < window_) return;
    for (uint32_t k = 0; k < format_.channels; ++k) {
        const double s = late_[first * format_.channels + k];
        out.push_back(reduced_ ? std::clamp(s * sum_ / double(window_), -1.0, 1.0) : s);
    }
}
void Limiter::finish(std::vector<bridge::Chunk>& out) {
    if (!format_.rate) return;
    bridge::Chunk c{format_.rate, format_.channels, format_.mask, {}};
    for (size_t i = 1; i < window_; ++i) push(nullptr, c.samples);
    if (!c.samples.empty()) out.push_back(std::move(c));
    reset();
}
bridge::ProcessResult Limiter::process(const std::vector<bridge::Chunk>& in, uint32_t flags) {
    bridge::ProcessResult r;
    for (auto& c : in) {
        if (c.samples.empty()) continue;
        const Format format{c.rate, c.channels, c.channelMask, 0, false};
        if (!format_.sameStream(format)) { finish(r.chunks); start(format); }
        bridge::Chunk o{c.rate, c.channels, c.channelMask, {}};
        o.samples.reserve(c.samples.size());
        for (size_t i = 0; i < c.frames(); ++i) push(&c.samples[i * c.channels], o.samples);
        if (!o.samples.empty()) r.chunks.push_back(std::move(o));
    }
    if (flags & bridge::kFlush) finish(r.chunks);
    if (format_.rate) r.latency = double(std::min(count_, window_ - 1)) / format_.rate;
    return r;
}

// Crossfader

bridge::Bytes CrossfaderSettings::preset() const { return words({length}); }
CrossfaderSettings CrossfaderSettings::from(const bridge::Bytes& preset) {
    int64_t length = 0;
    if (!read(preset, {&length}) || length < 0 || length > kMost) return {};
    return {uint32_t(length)};
}
size_t Crossfader::length() const {
    std::lock_guard lock(mutex_);
    return size_t(uint64_t(settings_.length) * format_.rate / 1000);
}
void Crossfader::reset() {
    format_ = {};
    held_.clear();
    front_ = at_ = track_ = faded_ = fade_ = 0;
    ended_ = false;
}
void Crossfader::take(size_t frames, std::vector<bridge::Chunk>& out) {
    if (!frames) return;
    const uint32_t n = format_.channels;
    out.push_back({format_.rate, n, format_.mask, {held_.begin() + long(front_ * n), held_.begin() + long((front_ + frames) * n)}});
    front_ += frames;
    if (front_ * n < held_.size() / 2) return; // not each time, as it may be a lot
    held_.erase(held_.begin(), held_.begin() + long(front_ * n));
    at_ -= front_;
    front_ = 0;
}
// The next track begins before the end of the last one, which fades out from there
void Crossfader::overlap() {
    ended_ = false;
    const uint32_t n = format_.channels;
    fade_ = std::min({length(), track_ / 2, at_ - front_});
    faded_ = track_ = 0;
    at_ -= fade_;
    held_.resize(std::min(held_.size(), (at_ + fade_) * n)); // of a track before that one
    for (size_t i = 0; i < fade_; ++i) {
        const double gain = std::cos(kHalfPi * (double(i) + 0.5) / double(fade_));
        for (uint32_t k = 0; k < n; ++k) held_[(at_ + i) * n + k] *= gain;
    }
}
bridge::ProcessResult Crossfader::process(const std::vector<bridge::Chunk>& in, uint32_t flags) {
    bridge::ProcessResult r;
    for (auto& c : in) {
        if (c.samples.empty()) continue;
        const Format format{c.rate, c.channels, c.channelMask, 0, false};
        if (!format_.sameStream(format)) {
            take(held(), r.chunks);
            reset();
            format_ = format;
        }
        if (ended_) overlap();
        const uint32_t n = c.channels;
        if (held_.size() < (at_ + c.frames()) * n) held_.resize((at_ + c.frames()) * n);
        for (size_t i = 0; i < c.frames(); ++i, ++at_) {
            const double gain = faded_ < fade_ ? std::sin(kHalfPi * (double(faded_++) + 0.5) / double(fade_)) : 1;
            for (uint32_t k = 0; k < n; ++k) held_[at_ * n + k] += c.samples[i * n + k] * gain;
        }
        track_ += c.frames();
        if (const size_t keep = length(); at_ > front_ + keep) take(at_ - front_ - keep, r.chunks);
    }
    if (flags & bridge::kEndOfTrack && track_) ended_ = true;
    if (flags & bridge::kFlush) { take(held(), r.chunks); reset(); }
    if (format_.rate) r.latency = double(at_ - front_) / format_.rate;
    return r;
}

// Silence

bridge::Bytes SkipSilenceSettings::preset() const { return words({length, level}); }
SkipSilenceSettings SkipSilenceSettings::from(const bridge::Bytes& preset) {
    int64_t length = 0, level = 0;
    if (!read(preset, {&length, &level}) || length < 0 || length > 60000 || level < -200 || level > -20) return {};
    return {uint32_t(length), int32_t(level)};
}
bridge::ProcessResult SkipSilence::process(const std::vector<bridge::Chunk>& in, uint32_t) {
    SkipSilenceSettings s;
    { std::lock_guard lock(mutex_); s = settings_; }
    const double most = std::pow(10, s.level / 20.0), keep = s.length / 1000.0;
    bridge::ProcessResult r;
    for (auto& c : in) {
        if (c.samples.empty() || !c.rate) continue;
        bridge::Chunk o{c.rate, c.channels, c.channelMask, {}};
        o.samples.reserve(c.samples.size());
        for (size_t i = 0; i < c.frames(); ++i) {
            const double* f = &c.samples[i * c.channels];
            const bool silent = std::all_of(f, f + c.channels, [&](double v) { return std::abs(v) <= most; });
            silent_ = silent ? silent_ + 1.0 / c.rate : 0;
            if (silent_ <= keep + 1e-9) o.samples.insert(o.samples.end(), f, f + c.channels);
        }
        if (!o.samples.empty()) r.chunks.push_back(std::move(o));
    }
    return r;
}

} // namespace lv::audio
