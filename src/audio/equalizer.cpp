#include "equalizer.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <sstream>

namespace lv::audio {
namespace {

constexpr size_t kBands = EqualizerBands::kCount;
constexpr uint8_t kVersion = 1;
constexpr double kShare = 0.4;  // of a band's decibels that its filter still has at the next band
constexpr double kFade = 0.02;  // seconds from one setting to another

double toGain(double decibels) { return std::pow(10, decibels / 20); }

// Solves m x = v, which has a solution for all bands there are
void solve(std::array<std::array<double, kBands>, kBands> m, std::array<double, kBands>& v, size_t n) {
    for (size_t c = 0; c < n; ++c) {
        size_t best = c;
        for (size_t r = c + 1; r < n; ++r) if (std::abs(m[r][c]) > std::abs(m[best][c])) best = r;
        std::swap(m[c], m[best]);
        std::swap(v[c], v[best]);
        for (size_t r = c + 1; r < n; ++r) {
            const double f = m[r][c] / m[c][c];
            for (size_t k = c; k < n; ++k) m[r][k] -= f * m[c][k];
            v[r] -= f * v[c];
        }
    }
    for (size_t c = n; c-- > 0;) {
        for (size_t k = c + 1; k < n; ++k) v[c] -= m[c][k] * v[k];
        v[c] /= m[c][c];
    }
}

} // namespace

bridge::Bytes EqualizerBands::preset() const {
    bridge::Bytes out{kVersion};
    for (int g : gains) out.push_back(uint8_t(int8_t(g)));
    return out;
}
EqualizerBands EqualizerBands::from(const bridge::Bytes& preset) {
    EqualizerBands out;
    if (preset.size() != kCount + 1 || preset[0] != kVersion) return out;
    for (size_t i = 0; i < kCount; ++i) out.gains[i] = std::clamp(int(int8_t(preset[i + 1])), -kMost, kMost);
    return out;
}
std::string EqualizerBands::text() const {
    std::string out;
    for (int g : gains) out += std::to_string(g) + "\n";
    return out;
}
EqualizerBands EqualizerBands::read(const std::string& text) {
    EqualizerBands out;
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    for (int& g : out.gains) {
        double value;
        if (!(in >> value) || !std::isfinite(value)) throw std::runtime_error("this is not an equalizer preset");
        g = int(std::lround(std::clamp(value, double(-kMost), double(kMost))));
    }
    return out;
}

// Each band is a peaking filter. Neighbours overlap, so their gains are chosen such that together they have
// what is wanted at every band.
std::vector<Equalizer::Filter> Equalizer::design(const EqualizerBands& bands, double rate) {
    if (bands.flat()) return {};
    constexpr double pi = std::numbers::pi;
    size_t n = 0;
    while (n < kBands && EqualizerBands::kFrequencies[n] < rate * 0.47) ++n;
    const auto angle = [&](size_t i) { return 2 * pi * EqualizerBands::kFrequencies[i] / rate; };
    const auto filter = [&](size_t i, double decibels) {
        const double w = angle(i), width = std::min(w * std::numbers::sqrt2 / 2, pi * 0.9); // half an octave to both sides
        if (std::abs(decibels) < 1e-6) return Filter{1, 0, 0, 0, 0};
        const double gain = toGain(decibels), edge = toGain(decibels * kShare);
        const double beta = std::sqrt(std::abs(edge * edge - 1) / std::abs(gain * gain - edge * edge)) * std::tan(width / 2), scale = 1 / (1 + beta), turn = -2 * std::cos(w) * scale;
        return Filter{(1 + gain * beta) * scale, turn, (1 - gain * beta) * scale, turn, (1 - beta) * scale};
    };
    const auto level = [&](const Filter& f, double w) { // in decibels
        const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
        const double top = std::pow(f.b0 + f.b1 * c1 + f.b2 * c2, 2) + std::pow(f.b1 * s1 + f.b2 * s2, 2), below = std::pow(1 + f.a1 * c1 + f.a2 * c2, 2) + std::pow(f.a1 * s1 + f.a2 * s2, 2);
        return 10 * std::log10(top / below);
    };
    std::array<double, kBands> gains{};
    for (size_t i = 0; i < n; ++i) gains[i] = bands.gains[i];
    std::vector<Filter> out(n);
    for (int round = 0; round < 6; ++round) {
        // How much each filter does at each band per decibel depends a little on its gain, hence the rounds
        std::array<std::array<double, kBands>, kBands> share{};
        std::array<double, kBands> missing{};
        double most = 0;
        for (size_t i = 0; i < n; ++i) missing[i] = bands.gains[i];
        for (size_t b = 0; b < n; ++b) {
            out[b] = filter(b, gains[b]);
            const double probe = std::abs(gains[b]) < 0.5 ? 0.5 : gains[b];
            const Filter with = probe == gains[b] ? out[b] : filter(b, probe);
            for (size_t i = 0; i < n; ++i) {
                share[i][b] = level(with, angle(i)) / probe;
                missing[i] -= level(out[b], angle(i));
            }
        }
        for (size_t i = 0; i < n; ++i) most = std::max(most, std::abs(missing[i]));
        if (most < 0.01) break;
        solve(share, missing, n);
        for (size_t i = 0; i < n; ++i) gains[i] = std::clamp(gains[i] + missing[i], -60.0, 60.0);
    }
    for (size_t i = 0; i < n; ++i) out[i] = filter(i, gains[i]);
    return out;
}

void Equalizer::run(Setting& setting, std::vector<double>& samples, uint32_t channels) {
    setting.memory.resize(setting.filters.size() * channels);
    Memory* memory = setting.memory.data();
    for (const Filter& f : setting.filters) {
        for (uint32_t c = 0; c < channels; ++c, ++memory) {
            double one = memory->one, two = memory->two;
            for (size_t i = c; i < samples.size(); i += channels) {
                const double in = samples[i], out = f.b0 * in + one;
                one = f.b1 * in - f.a1 * out + two;
                two = f.b2 * in - f.a2 * out;
                samples[i] = out;
            }
            const auto tidy = [](double v) { return std::abs(v) < 1e-30 ? 0 : v; }; // numbers too small are slow to work with
            *memory = {tidy(one), tidy(two)};
        }
    }
}

bridge::ProcessResult Equalizer::process(const std::vector<bridge::Chunk>& in, uint32_t) {
    bridge::ProcessResult r{0, in};
    for (auto& chunk : r.chunks) {
        if (chunk.samples.empty() || !chunk.channels) continue;
        EqualizerBands wanted;
        { std::lock_guard lock(mutex_); wanted = wanted_; }
        if (chunk.rate != rate_ || chunk.channels != channels_) {
            rate_ = chunk.rate;
            channels_ = chunk.channels;
            now_ = {wanted, design(wanted, rate_), {}};
        } else if (now_.bands != wanted) {
            Setting next{wanted, design(wanted, rate_), {}};
            if (begun_) {
                if (next.filters.size() == now_.filters.size()) next.memory = now_.memory;
                std::vector<double> before = chunk.samples;
                run(now_, before, channels_);
                run(next, chunk.samples, channels_);
                const size_t frames = chunk.frames(), fade = std::min(frames, size_t(rate_ * kFade) + 1);
                for (size_t f = 0; f < fade; ++f)
                    for (uint32_t c = 0; c < channels_; ++c) {
                        double& s = chunk.samples[f * channels_ + c];
                        const double old = before[f * channels_ + c];
                        s = old + (s - old) * double(f + 1) / double(fade);
                    }
                now_ = std::move(next);
                continue;
            }
            now_ = std::move(next);
        }
        begun_ = true;
        if (!now_.filters.empty()) run(now_, chunk.samples, channels_);
    }
    return r;
}
void Equalizer::reset() { now_.memory.clear(); begun_ = false; }

} // namespace lv::audio
