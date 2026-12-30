#include "loudness.h"

#include <algorithm>
#include <numeric>

namespace lv::audio {
namespace {

constexpr double kSilence = -70, kBelow = -10; // LUFS, and LU below the loudness of what is no silence
double toLufs(double energy) { return -0.691 + 10 * std::log10(energy); }
double toEnergy(double lufs) { return std::pow(10, (lufs + 0.691) / 10); }

double filter(const double (&c)[5], double (&s)[2], double x) {
    const double y = c[0] * x + s[0];
    s[0] = c[1] * x - c[3] * y + s[1];
    s[1] = c[2] * x - c[4] * y;
    return y;
}

constexpr size_t kTaps = 48; // samples that count for a point between two of them: half before it, half after

// Points of the wave through the samples: a sinc within a Kaiser window. Right to 0.01 dB up to 0.93 of half the rate
std::vector<std::vector<double>> pointsBetween(uint32_t rate) {
    const int parts = rate < 96000 ? 4 : rate < 192000 ? 2 : 1; // the standard asks for 192 kHz
    const auto bessel = [](double x) { double sum = 1, term = 1; for (int i = 1; term > sum * 1e-12; ++i) sum += term *= x * x / (4.0 * i * i); return sum; };
    std::vector<std::vector<double>> out;
    for (int part = 1; part < parts; ++part) {
        std::vector<double> c(kTaps);
        for (size_t i = 0; i < kTaps; ++i) {
            const double x = double(i) - (kTaps / 2 - 1) - double(part) / parts, w = x / (kTaps / 2);
            c[i] = std::sin(M_PI * x) / (M_PI * x) * bessel(5.65 * std::sqrt(std::max(0.0, 1 - w * w)));
        }
        const double sum = std::accumulate(c.begin(), c.end(), 0.0);
        for (double& v : c) v /= sum;
        out.push_back(std::move(c));
    }
    return out;
}

} // namespace

// Only where all samples are known: next to a cut, as between tracks that belong together, silence would make peaks that are not there
void Loudness::findBetween(Channel& channel, const double* samples, size_t frames) {
    line_ = channel.last;
    for (size_t i = 0; i < frames; ++i) line_.push_back(samples[i * channels_.size()]);
    const size_t n = line_.size() < kTaps ? 0 : line_.size() - kTaps + 1;
    for (auto& c : between_) {
        wave_.assign(n, 0);
        static_assert(kTaps % 8 == 0);
        for (size_t k = 0; k < kTaps; k += 8) { // several at once, as this is most of the work
            const double *in = line_.data() + k, *f = &c[k];
            double* out = wave_.data();
            for (size_t i = 0; i < n; ++i)
                out[i] += f[0] * in[i] + f[1] * in[i + 1] + f[2] * in[i + 2] + f[3] * in[i + 3] + f[4] * in[i + 4] + f[5] * in[i + 5] + f[6] * in[i + 6] + f[7] * in[i + 7];
        }
        for (const double v : wave_) peak_ = std::max(peak_, std::fabs(v));
    }
    channel.last.assign(line_.end() - ptrdiff_t(std::min(line_.size(), kTaps - 1)), line_.end());
}

void Loudness::add(const Block& b) {
    if (b.format.dop) throw Error("cannot measure DSD that is kept as DoP");
    if (channels_.empty()) {
        format_ = b.format;
        step_ = std::max<size_t>(1, (format_.rate + 5) / 10);
        // The standard gives both filters for 48 kHz only. These are the analogue ones behind them, for any rate.
        {
            const double k = std::tan(M_PI * 1681.974450955533 / format_.rate), q = 0.7071752369554196, h = std::pow(10, 3.999843853973347 / 20), m = std::pow(h, 0.4996667741545416), a = 1 + k / q + k * k;
            const double c[] = {(h + m * k / q + k * k) / a, 2 * (k * k - h) / a, (h - m * k / q + k * k) / a, 2 * (k * k - 1) / a, (1 - k / q + k * k) / a};
            std::copy(c, c + 5, shelf_);
        }
        {
            const double k = std::tan(M_PI * 38.13547087602444 / format_.rate), q = 0.5003270373238773, a = 1 + k / q + k * k;
            const double c[] = {1, -2, 1, 2 * (k * k - 1) / a, (1 - k / q + k * k) / a};
            std::copy(c, c + 5, high_);
        }
        uint32_t mask = format_.mask ? format_.mask : defaultMask(format_.channels);
        for (uint32_t c = 0; c < format_.channels; ++c) {
            const uint32_t speaker = mask & (~mask + 1); // the lowest left, as channels are in that order
            mask &= ~speaker;
            const bool surround = speaker & (0x10 | 0x20 | 0x200 | 0x400);
            channels_.push_back({speaker == 0x8 ? 0 : surround ? 1.41 : 1, {}, {}, {}});
        }
        if (truePeak_) between_ = pointsBetween(format_.rate);
    }
    if (!b.format.sameStream(format_)) throw Error("the audio changes format midway");
    const size_t n = channels_.size();
    if (!between_.empty()) for (size_t c = 0; c < n; ++c) findBetween(channels_[c], b.samples.data() + c, b.frames());
    for (size_t at = 0; at < b.frames();) {
        const size_t count = std::min(step_ - inStep_, b.frames() - at);
        for (size_t c = 0; c < n; ++c) {
            Channel& channel = channels_[c];
            const double* s = &b.samples[at * n + c];
            double sum = 0, peak = peak_;
            for (size_t i = 0; i < count; ++i, s += n) {
                peak = std::max(peak, std::fabs(*s));
                const double y = filter(high_, channel.high, filter(shelf_, channel.shelf, *s));
                sum += y * y;
            }
            peak_ = peak;
            sum_ += sum * channel.weight;
            for (auto* state : {channel.shelf, channel.high}) // numbers near zero are very slow to calculate with
                for (int i : {0, 1}) if (std::fabs(state[i]) < 1e-30) state[i] = 0;
        }
        at += count;
        frames_ += count;
        if ((inStep_ += count) < step_) continue;
        steps_.push_back(sum_ / double(step_));
        total_ += sum_;
        sum_ = 0;
        inStep_ = 0;
    }
}

void Loudness::finish() {
    between_ = {};
    wave_ = line_ = {};
    channels_ = {};
    steps_.shrink_to_fit();
}

std::vector<double> Loudness::windows() const {
    if (steps_.size() < 4) return frames_ ? std::vector{(total_ + sum_) / double(frames_)} : std::vector<double>{}; // too short for one
    std::vector<double> out;
    for (size_t i = 3; i < steps_.size(); ++i) out.push_back((steps_[i - 3] + steps_[i - 2] + steps_[i - 1] + steps_[i]) / 4);
    return out;
}

double Loudness::of(const std::vector<const Loudness*>& tracks) {
    std::vector<double> all;
    for (auto* t : tracks) for (const double w : t->windows()) all.push_back(w);
    const auto above = [&](double least) {
        std::erase_if(all, [&](double w) { return !(w > least); });
        return all.empty() ? NAN : std::accumulate(all.begin(), all.end(), 0.0) / double(all.size());
    };
    const double loud = above(toEnergy(kSilence));
    return std::isnan(loud) ? NAN : toLufs(above(loud * std::pow(10, kBelow / 10)));
}

double replayGain(double lufs) { return std::isnan(lufs) ? 0 : -18 - lufs; }

} // namespace lv::audio
