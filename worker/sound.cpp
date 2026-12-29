// What visualisations ask the player for: the sound around what is being heard, and what notes are in it.
#include "host.h"

#include <SDK/vis.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <deque>
#include <mutex>

namespace {

using lv::bridge::Chunk;
using lv::bridge::SoundData;

constexpr double kPi = 3.14159265358979323846, kKept = 10, kMostKept = 60; // seconds

double seconds() {
    static const double each = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1.0 / double(f.QuadPart); }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) * each;
}

std::mutex g_mutex; // for what follows
struct Piece { double from; Chunk sound; double end() const { return from + double(sound.frames()) / sound.rate; } };
std::deque<Piece> g_pieces; // a new one where the format changes or something is missing
double g_time = 0, g_at = 0; // what was heard, and when
bool g_running = false, g_any = false;
std::atomic<double> g_kept{kKept};
std::atomic<bool> g_wanted{false}; // most components never look at it, and it is much

double timeNow() { return g_running && !filmRuns() ? g_time + std::min(seconds() - g_at, 1.0) : g_time; } // the player tells more often

void mixDown(Chunk& c, t_uint32 mode) {
    if (mode == visualisation_stream_v2::channel_mode_default || c.channels < 2) return;
    constexpr uint32_t kBack = audio_chunk::channel_back_left | audio_chunk::channel_back_right | audio_chunk::channel_back_center | audio_chunk::channel_side_left | audio_chunk::channel_side_right;
    std::vector<uint32_t> which;
    uint32_t mask = 0;
    if (mode != visualisation_stream_v2::channel_mode_mono) {
        const uint32_t all = c.channelMask ? c.channelMask : audio_chunk::g_guess_channel_config(c.channels);
        for (uint32_t bit = 1, i = 0; bit && i < c.channels; bit <<= 1) {
            if (!(all & bit)) continue;
            if (((bit & kBack) != 0) == (mode == visualisation_stream_v2::channel_mode_backonly)) { which.push_back(i); mask |= bit; }
            ++i;
        }
        if (which.empty() || which.size() == c.channels) return;
    }
    const size_t frames = c.frames(), channels = c.channels, wanted = which.empty() ? 1 : which.size();
    std::vector<double> out(frames * wanted);
    for (size_t f = 0; f < frames; ++f) {
        const double* from = &c.samples[f * channels];
        if (which.empty()) { for (size_t i = 0; i < channels; ++i) out[f] += from[i] / double(channels); }
        else for (size_t i = 0; i < wanted; ++i) out[f * wanted + i] = from[which[i]];
    }
    c.samples = std::move(out);
    c.channels = uint32_t(wanted);
    c.channelMask = which.empty() ? uint32_t(audio_chunk::channel_config_mono) : mask;
}

void give(audio_chunk& out, const Chunk& c) {
    std::vector<audio_sample> samples(c.samples.begin(), c.samples.end());
    out.set_data(samples.data(), c.frames(), c.channels, c.rate, c.channelMask ? c.channelMask : audio_chunk::g_guess_channel_config(c.channels));
}

void transform(std::vector<std::complex<double>>& v) { // the size is a power of two
    const size_t n = v.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(v[i], v[j]);
    }
    std::vector<std::complex<double>> turns(n / 2);
    for (size_t i = 0; i < n / 2; ++i) turns[i] = std::polar(1.0, -2 * kPi * double(i) / double(n));
    for (size_t size = 2; size <= n; size *= 2)
        for (size_t start = 0; start < n; start += size)
            for (size_t k = 0; k < size / 2; ++k) {
                const auto a = v[start + k], b = v[start + k + size / 2] * turns[k * (n / size)];
                v[start + k] = a + b;
                v[start + k + size / 2] = a - b;
            }
}

// A full-scale sine is 1. centre: the frame that counts most
void spectrumOf(const Chunk& c, audio_chunk& out, size_t size, double centre, bool gauss) {
    std::vector<double> window(size, 1.0);
    if (gauss) for (size_t i = 0; i < size; ++i) { const double d = (double(i) - centre) / (double(size) / 2 * 0.4); window[i] = std::exp(-0.5 * d * d); }
    double sum = 0;
    for (const double w : window) sum += w;
    const size_t frames = c.frames();
    std::vector<audio_sample> all(size / 2 * c.channels);
    std::vector<std::complex<double>> v(size);
    for (uint32_t channel = 0; channel < c.channels; ++channel) {
        for (size_t i = 0; i < size; ++i) v[i] = i < frames ? c.samples[i * c.channels + channel] * window[i] : 0.0;
        transform(v);
        for (size_t i = 0; i < size / 2; ++i) all[i * c.channels + channel] = audio_sample(sum > 0 ? std::abs(v[i]) * (i ? 2 : 1) / sum : 0);
    }
    out.set_data(all.data(), size / 2, c.channels, c.rate, c.channelMask ? c.channelMask : audio_chunk::g_guess_channel_config(c.channels));
}

class Stream : public visualisation_stream_v3 { // used in any thread
    const bool gauss_;
    std::atomic<t_uint32> mode_{channel_mode_default};

    // frames of 0: as many as last that long
    bool sound(Chunk& out, double from, double length, size_t frames) const {
        if (!std::isfinite(from) || !(length >= 0 && length <= kMostKept)) return false;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            for (auto p = g_pieces.rbegin(); p != g_pieces.rend(); ++p) {
                const Chunk& c = p->sound;
                if (from < p->from - 0.5 / c.rate) continue;
                const size_t first = size_t(std::max(0LL, std::llround((from - p->from) * c.rate))), count = frames ? frames : size_t(std::llround(length * c.rate));
                if (!count || first + count > c.frames()) return false;
                out = {c.rate, c.channels, c.channelMask, {c.samples.begin() + ptrdiff_t(first * c.channels), c.samples.begin() + ptrdiff_t((first + count) * c.channels)}};
                break;
            }
        }
        if (out.samples.empty()) return false;
        mixDown(out, mode_);
        return true;
    }
    Chunk silence() const {
        Chunk c{44100, 2, audio_chunk::channel_config_stereo, {}};
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_pieces.empty()) { const Chunk& s = g_pieces.back().sound; c = {s.rate, s.channels, s.channelMask, {}}; }
        return c;
    }
    static bool powerOfTwo(size_t n) { return n >= 2 && n <= 1u << 20 && !(n & (n - 1)); }

public:
    explicit Stream(unsigned flags) : gauss_((flags & visualisation_manager::KStreamFlagNewFFT) != 0) {}
    bool get_absolute_time(double& out) override {
        std::lock_guard<std::mutex> lock(g_mutex);
        out = g_any ? timeNow() : 0;
        return g_any;
    }
    bool get_chunk_absolute(audio_chunk& out, double from, double length) override {
        Chunk c;
        if (!sound(c, from, length, 0)) return false;
        give(out, c);
        return true;
    }
    bool get_spectrum_absolute(audio_chunk& out, double at, unsigned size) override {
        if (!powerOfTwo(size)) return false;
        const uint32_t rate = silence().rate;
        Chunk c;
        if (!sound(c, at - double(size) / 2 / rate, 0, size)) return false;
        spectrumOf(c, out, size, double(size) / 2, gauss_);
        return true;
    }
    void make_fake_chunk_absolute(audio_chunk& out, double, double length) override {
        Chunk c = silence();
        c.samples.assign(size_t(std::llround(std::clamp(length, 0.0, kMostKept) * c.rate)) * c.channels, 0.0);
        mixDown(c, mode_);
        give(out, c);
    }
    void make_fake_spectrum_absolute(audio_chunk& out, double, unsigned size) override {
        if (!powerOfTwo(size)) throw pfc::exception_invalid_params();
        Chunk c = silence();
        c.samples.assign(size_t(size / 2) * c.channels, 0.0);
        mixDown(c, mode_);
        give(out, c);
    }
    void request_backlog(double length) override {
        const double wanted = std::clamp(length, kKept, kMostKept);
        if (wanted > g_kept) g_kept = wanted;
    }
    void set_channel_mode(t_uint32 mode) override { mode_ = mode; }
    void chunk_to_spectrum(audio_chunk const& in, audio_chunk& out, double centre) override {
        const size_t frames = in.get_sample_count();
        size_t size = 2;
        while (size < frames && size < 1u << 20) size *= 2;
        Chunk c{in.get_srate(), in.get_channels(), in.get_channel_config(), {}};
        c.samples.assign(in.get_data(), in.get_data() + frames * in.get_channels());
        spectrumOf(c, out, size, centre * c.rate, gauss_);
    }
};

class Manager : public visualisation_manager {
public:
    void create_stream(service_ptr_t<visualisation_stream>& out, unsigned flags) override { g_wanted = true; out = new service_impl_t<Stream>(flags); }
};
service_factory_single_t<Manager> g_manager;

} // namespace

void useSound(SoundData data) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const double expected = timeNow(), off = data.now - expected;
    if (data.now < g_time - 1) g_pieces.clear(); // another clock
    g_time = data.running && g_running && !filmRuns() && std::abs(off) < 0.05 ? expected + off * 0.1 : data.now; // evens out what the output is not sure of
    g_at = seconds();
    g_running = data.running;
    g_any |= data.running;
    double from = data.from;
    for (auto& c : data.chunks) {
        if (!c.frames()) continue;
        const double length = double(c.frames()) / c.rate;
        Piece* last = g_pieces.empty() ? nullptr : &g_pieces.back();
        if (last && last->sound.rate == c.rate && last->sound.channels == c.channels && last->sound.channelMask == c.channelMask && std::abs(last->end() - from) < 1.5 / c.rate)
            last->sound.samples.insert(last->sound.samples.end(), c.samples.begin(), c.samples.end());
        else g_pieces.push_back({from, std::move(c)});
        from += length;
    }
    const double oldest = g_time - (g_wanted ? g_kept.load() : 1);
    while (!g_pieces.empty() && g_pieces.front().end() < oldest) g_pieces.pop_front();
    if (!g_pieces.empty() && g_pieces.front().from < oldest - (g_wanted ? 2 : 0.5)) { // not each time, as the rest has to move
        Piece& p = g_pieces.front();
        const size_t frames = size_t((oldest - p.from) * p.sound.rate);
        p.sound.samples.erase(p.sound.samples.begin(), p.sound.samples.begin() + ptrdiff_t(frames * p.sound.channels));
        p.from += double(frames) / p.sound.rate;
    }
}

void soundOver() { // nothing plays any more
    std::lock_guard<std::mutex> lock(g_mutex);
    g_any = g_running = false;
}
