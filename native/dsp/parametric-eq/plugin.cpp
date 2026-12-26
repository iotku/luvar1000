// A parametric equalizer. Its setting is a text in the format of Equalizer APO, which AutoEq writes as ParametricEQ.txt.
#include "native.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <mutex>
#include <optional>

namespace lv::native {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kFade = 0.02; // seconds from one setting to another

enum class Type { Peak, LowShelf, HighShelf, LowPass, HighPass, Notch, BandPass };
struct Band { Type type; double frequency, gain, q; bool operator==(const Band&) const = default; };
struct Curve { double preamp = 0; std::vector<Band> bands; bool operator==(const Curve&) const = default; };

struct Wrong : std::runtime_error { using std::runtime_error::runtime_error; };

std::vector<std::string> wordsOf(const std::string& line) { // in lower case
    std::vector<std::string> out(1);
    for (char c : line) {
        if (c == ' ' || c == '\t' || c == '\r') { if (!out.back().empty()) out.emplace_back(); }
        else out.back() += c >= 'A' && c <= 'Z' ? char(c + 32) : c;
    }
    if (out.back().empty()) out.pop_back();
    return out;
}
double numberIn(const std::vector<std::string>& w, size_t at, const char* what, double least, double most) {
    if (at >= w.size()) throw Wrong(std::string("the ") + what + " is missing");
    const char *from = w[at].data(), *end = from + w[at].size();
    if (*from == '+') ++from;
    double v = 0;
    const auto r = std::from_chars(from, end, v);
    if (r.ec != std::errc() || r.ptr != end) throw Wrong(std::string("the ") + what + " is not a number: " + w[at]);
    if (!(v >= least && v <= most)) throw Wrong(std::string("the ") + what + " is out of range: " + w[at]);
    return v;
}
// Such as "Filter 1: ON PK Fc 105 Hz Gain -3.2 dB Q 0.70"; nothing if it is off
std::optional<Band> readBand(const std::vector<std::string>& w, size_t at) {
    if (at < w.size() && w[at] == "off") return {};
    if (at >= w.size() || w[at] != "on") throw Wrong("ON or OFF is missing");
    if (++at >= w.size()) throw Wrong("the type is missing");
    static const std::map<std::string, Type> types{{"pk", Type::Peak}, {"peq", Type::Peak}, {"ls", Type::LowShelf}, {"lsc", Type::LowShelf}, {"hs", Type::HighShelf}, {"hsc", Type::HighShelf},
                                                   {"lp", Type::LowPass}, {"lpq", Type::LowPass}, {"hp", Type::HighPass}, {"hpq", Type::HighPass}, {"no", Type::Notch}, {"bp", Type::BandPass}};
    if (w[at] == "none") return {};
    const auto type = types.find(w[at]);
    if (type == types.end()) throw Wrong("unknown type of filter: " + w[at]);
    Band b{type->second, 0, 0, 0};
    const bool gains = b.type == Type::Peak || b.type == Type::LowShelf || b.type == Type::HighShelf;
    bool gained = false;
    for (++at; at < w.size();) {
        if (w[at] == "fc") {
            b.frequency = numberIn(w, at + 1, "frequency", 1, 200000);
            at += 2;
            if (at < w.size() && w[at] == "hz") ++at;
        } else if (w[at] == "gain") {
            b.gain = numberIn(w, at + 1, "gain", -60, 60);
            gained = true;
            at += 2;
            if (at < w.size() && w[at] == "db") ++at;
        } else if (w[at] == "q") {
            b.q = numberIn(w, at + 1, "Q", 0.01, 1000);
            at += 2;
        } else if (w[at] == "bw" && at + 1 < w.size() && w[at + 1] == "oct") {
            b.q = 1 / (2 * std::sinh(std::log(2.0) / 2 * numberIn(w, at + 2, "bandwidth", 0.001, 12)));
            at += 3;
        } else throw Wrong("not understood: " + w[at]);
    }
    if (!b.frequency) throw Wrong("the frequency (Fc) is missing");
    if (gains && !gained) throw Wrong("the gain is missing");
    if (!b.q) {
        if (b.type != Type::LowPass && b.type != Type::HighPass) throw Wrong("the Q is missing");
        b.q = std::sqrt(0.5);
    }
    return b;
}
// Throws Wrong. Nothing is passed over in silence: half of a correction would sound wrong
Curve readCurve(const std::string& text) {
    Curve c;
    size_t number = 0;
    for (size_t at = text.compare(0, 3, "\xEF\xBB\xBF") ? 0 : 3; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        const auto w = wordsOf(text.substr(at, end - at));
        at = end + 1;
        ++number;
        if (w.empty() || w[0][0] == '#') continue;
        try {
            if (w[0] == "preamp:") {
                c.preamp += numberIn(w, 1, "preamp", -100, 60);
                if (w.size() > 3 || (w.size() == 3 && w[2] != "db")) throw Wrong("not understood: " + w.back());
            } else if (w[0] == "filter:" || (w[0] == "filter" && w.size() > 1 && w[1].back() == ':')) {
                if (const auto b = readBand(w, w[0] == "filter:" ? 1 : 2)) c.bands.push_back(*b);
                if (c.bands.size() > 200) throw Wrong("too many filters");
            } else if (w[0] == "graphiceq:") throw Wrong("this is a graphic equalizer's curve; load the file ParametricEQ.txt instead");
            else throw Wrong("not understood: " + w[0]);
        } catch (const Wrong& e) { throw Wrong("Line " + std::to_string(number) + ": " + e.what()); }
    }
    return c;
}

struct Filter { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
struct Memory { double one = 0, two = 0; };

// After Robert Bristow-Johnson's "Cookbook formulae for audio EQ biquad filter coefficients", as Equalizer APO does it
Filter design(const Band& b, double rate) {
    if (b.frequency >= rate / 2 && (b.type == Type::Peak || b.type == Type::Notch || b.type == Type::HighShelf || b.type == Type::LowPass)) return {}; // above all that there is
    const double w = 2 * kPi * std::min(b.frequency / rate, 0.499), cs = std::cos(w), alpha = std::sin(w) / (2 * b.q), a = std::pow(10, b.gain / 40), root = 2 * std::sqrt(a) * alpha;
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (b.type) {
    case Type::Peak: b0 = 1 + alpha * a; b1 = -2 * cs; b2 = 1 - alpha * a; a0 = 1 + alpha / a; a1 = -2 * cs; a2 = 1 - alpha / a; break;
    case Type::LowShelf:
        b0 = a * (a + 1 - (a - 1) * cs + root); b1 = 2 * a * (a - 1 - (a + 1) * cs); b2 = a * (a + 1 - (a - 1) * cs - root);
        a0 = a + 1 + (a - 1) * cs + root; a1 = -2 * (a - 1 + (a + 1) * cs); a2 = a + 1 + (a - 1) * cs - root;
        break;
    case Type::HighShelf:
        b0 = a * (a + 1 + (a - 1) * cs + root); b1 = -2 * a * (a - 1 + (a + 1) * cs); b2 = a * (a + 1 + (a - 1) * cs - root);
        a0 = a + 1 - (a - 1) * cs + root; a1 = 2 * (a - 1 - (a + 1) * cs); a2 = a + 1 - (a - 1) * cs - root;
        break;
    case Type::LowPass: b0 = b2 = (1 - cs) / 2; b1 = 1 - cs; a0 = 1 + alpha; a1 = -2 * cs; a2 = 1 - alpha; break;
    case Type::HighPass: b0 = b2 = (1 + cs) / 2; b1 = -(1 + cs); a0 = 1 + alpha; a1 = -2 * cs; a2 = 1 - alpha; break;
    case Type::Notch: b0 = b2 = 1; b1 = -2 * cs; a0 = 1 + alpha; a1 = -2 * cs; a2 = 1 - alpha; break;
    case Type::BandPass: b0 = alpha; b1 = 0; b2 = -alpha; a0 = 1 + alpha; a1 = -2 * cs; a2 = 1 - alpha; break;
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

class ParametricEq : public Dsp {
public:
    explicit ParametricEq(Curve curve) : wanted_(std::move(curve)) {}
    void set(const Settings& s) override {
        Curve c;
        try { c = readCurve(s.text("filters")); } catch (const Wrong&) { return; } // the window says so
        std::lock_guard lock(mutex_);
        wanted_ = std::move(c);
    }
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t) override {
        bridge::ProcessResult r{0, in};
        for (auto& chunk : r.chunks) {
            if (chunk.samples.empty() || !chunk.channels || !chunk.rate) continue;
            Curve wanted;
            { std::lock_guard lock(mutex_); wanted = wanted_; }
            const bool same = chunk.rate == rate_ && chunk.channels == channels_;
            if (same && now_.curve == wanted) { now_.run(chunk.samples, channels_); begun_ = true; continue; }
            State next(std::move(wanted), chunk.rate, chunk.channels);
            if (same && begun_) { // from what is heard to what is wanted, without a click
                if (next.filters.size() == now_.filters.size()) next.memory = now_.memory;
                auto before = chunk.samples;
                now_.run(before, channels_);
                next.run(chunk.samples, channels_);
                const size_t fade = std::min(chunk.frames(), size_t(rate_ * kFade) + 1);
                for (size_t i = 0; i < fade * channels_; ++i) chunk.samples[i] = before[i] + (chunk.samples[i] - before[i]) * double(i / channels_ + 1) / double(fade);
            } else next.run(chunk.samples, chunk.channels);
            now_ = std::move(next);
            rate_ = chunk.rate;
            channels_ = chunk.channels;
            begun_ = true;
        }
        return r;
    }
    void reset() override {
        std::fill(now_.memory.begin(), now_.memory.end(), Memory{});
        begun_ = false;
    }

private:
    struct State {
        State() = default;
        State(Curve c, uint32_t rate, uint32_t channels) : curve(std::move(c)), gain(std::pow(10, curve.preamp / 20)) {
            for (auto& b : curve.bands) filters.push_back(design(b, rate));
            memory.resize(filters.size() * channels);
        }
        void run(std::vector<double>& samples, uint32_t channels) {
            if (gain != 1) for (double& s : samples) s *= gain;
            Memory* m = memory.data();
            for (const Filter& f : filters)
                for (uint32_t c = 0; c < channels; ++c, ++m) {
                    double one = m->one, two = m->two;
                    for (size_t i = c; i < samples.size(); i += channels) {
                        const double in = samples[i], out = f.b0 * in + one;
                        one = f.b1 * in - f.a1 * out + two;
                        two = f.b2 * in - f.a2 * out;
                        samples[i] = out;
                    }
                    const auto tidy = [](double v) { return std::abs(v) < 1e-30 ? 0 : v; }; // numbers too small are slow to work with
                    *m = {tidy(one), tidy(two)};
                }
        }
        Curve curve;
        double gain = 1;
        std::vector<Filter> filters;
        std::vector<Memory> memory; // channels of each filter
    };
    std::mutex mutex_;
    Curve wanted_;
    // Of the thread that calls process():
    State now_;
    uint32_t rate_ = 0, channels_ = 0;
    bool begun_ = false; // something was heard with it, so changes must be smooth
};

} // namespace
} // namespace lv::native

LUVAR_DSP(parametric_eq) {
    return {
        .name = "Parametric equalizer",
        .about = "Any number of filters, each with a frequency, gain and Q. Reads the settings of Equalizer APO, and so the headphone corrections that AutoEq offers as ParametricEQ.txt.",
        .settings = {Setting::text("filters", "Filters", "*.txt", "Preamp: -6.0 dB\nFilter 1: ON PK Fc 1000 Hz Gain 3.0 dB Q 1.41\n\nOr load the file ParametricEQ.txt that AutoEq has for your headphones.")},
        .make = [](const Settings& s) { return std::make_unique<ParametricEq>(readCurve(s.text("filters"))); },
        .problem = [](const Settings& s) -> std::string { try { readCurve(s.text("filters")); return ""; } catch (const Wrong& e) { return e.what(); } },
    };
}
