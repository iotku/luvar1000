#include "check.h"

#include <complex>

namespace lv::native {

DspPlugin dsp_parametric_eq();

static Settings with(const std::string& text) {
    const auto p = dsp_parametric_eq();
    Settings s(p.settings);
    s.set(p.settings[0], text);
    return s;
}
static double level(const std::string& text, double frequency, uint32_t rate = 48000) { // in dB, once it is steady
    const auto dsp = dsp_parametric_eq().make(with(text));
    const Samples in = sine(frequency, rate, 2, 2);
    return loudness(run(*dsp, in, rate, 2), in.size() / 2) - loudness(in, in.size() / 2);
}

// The response of a whole correction at any frequency, against the analogue filters that the formulas come from, worked out apart from the plugin.
// MathAudio Headphone EQ, a component, gives the same for such a file, but for the volume, which it chooses itself
static void exact() {
    struct Band { const char* type; double frequency, gain, q; };
    const std::vector<Band> bands{{"LSC", 105, -3, 0.7}, {"PK", 6430, -4.2, 0.97}, {"PK", 3684, 6.8, 2.88}, {"PK", 139, -3.9, 4.92}, {"HSC", 10000, -5.4, 0.7}, {"PK", 45, 1.3, 1.74}};
    std::string text = "Preamp: -5.1 dB\n";
    for (auto& b : bands) text += std::string("Filter 1: ON ") + b.type + " Fc " + std::to_string(b.frequency) + " Hz Gain " + std::to_string(b.gain) + " dB Q " + std::to_string(b.q) + "\n";
    using C = std::complex<double>;
    const double pi = std::acos(-1.0);
    for (uint32_t rate : {44100u, 48000u, 96000u, 192000u}) {
        Samples impulse(rate, 0.0);
        impulse[0] = 1;
        const Samples out = run(*dsp_parametric_eq().make(with(text)), impulse, rate, 1);
        for (double f : {20, 45, 93, 105, 139, 213, 1000, 3000, 3684, 6430, 10000, 15000, 20000}) {
            C is = 0, step = std::polar(1.0, -2 * pi * f / rate), turn = 1, wanted = std::pow(10, -5.1 / 20);
            for (double s : out) { is += s * turn; turn *= step; }
            for (auto& b : bands) {
                const double a = std::pow(10, b.gain / 40), r = std::sqrt(a) / b.q;
                const C s(0, std::tan(pi * f / rate) / std::tan(pi * b.frequency / rate));
                const std::string type = b.type;
                wanted *= type == "PK" ? (s * s + s * a / b.q + 1.0) / (s * s + s / (a * b.q) + 1.0) : type == "LSC" ? a * (s * s + r * s + a) / (a * s * s + r * s + 1.0) : a * (a * s * s + r * s + 1.0) / (s * s + r * s + a);
            }
            CHECK(std::abs(is - wanted) < 1e-6 * std::abs(wanted)); // phase, too
        }
    }
}

void ownTests() {
    exact();
    const auto p = dsp_parametric_eq();
    const auto is = [](double a, double b) { return std::abs(a - b) < 0.02; };
    const Samples n = noise(20000);
    for (auto* flat : {"", "# nothing\r\n\r\n", "Preamp: 0 dB\n", "Filter 1: OFF PK Fc 100 Hz Gain 5 dB Q 1\nFilter 2: ON None"}) CHECK(run(*p.make(with(flat)), n, 44100, 2) == n); // not a bit changes

    // As AutoEq writes it
    const std::string file = "Preamp: -6.2 dB\r\nFilter 1: ON LSC Fc 105 Hz Gain 5.5 dB Q 0.70\r\nFilter 2: ON PK Fc 2150 Hz Gain -4.3 dB Q 3.10\r\nFilter 3: ON HSC Fc 10000 Hz Gain -2.0 dB Q 0.70\r\n";
    CHECK(p.problem(with(file)).empty());
    for (uint32_t rate : {44100u, 48000u, 96000u, 192000u}) {
        CHECK(is(level("Filter 1: ON PK Fc 1000 Hz Gain -3.2 dB Q 0.70", 1000, rate), -3.2));
        CHECK(std::abs(level("Filter 1: ON PK Fc 1000 Hz Gain 6 dB Q 5", 100, rate)) < 0.05);
        CHECK(is(level("Filter: ON LSC Fc 1000 Hz Gain 5.5 dB Q 0.7071", 1000, rate), 2.75) && is(level("Filter: ON LSC Fc 1000 Hz Gain 5.5 dB Q 0.7071", 20, rate), 5.5) && is(level("Filter: ON LS Fc 1000 Hz Gain 5.5 dB Q 0.7071", 15000, rate), 0));
        CHECK(is(level("Filter: ON HSC Fc 1000 Hz Gain -8 dB Q 0.7071", 1000, rate), -4) && is(level("Filter: ON HSC Fc 1000 Hz Gain -8 dB Q 0.7071", 20, rate), 0) && is(level("Filter: ON HS Fc 1000 Hz Gain -8 dB Q 0.7071", 15000, rate), -8));
        CHECK(is(level("Filter: ON LP Fc 1000 Hz", 1000, rate), -3.01) && level("Filter: ON LPQ Fc 1000 Hz Q 0.7", 10000, rate) < -39);
        CHECK(is(level("Filter: ON HP Fc 1000 Hz", 1000, rate), -3.01) && level("Filter: ON HPQ Fc 1000 Hz Q 0.7", 100, rate) < -39);
        CHECK(level("Filter: ON NO Fc 1000 Hz Q 10", 1000, rate) < -60 && is(level("Filter: ON BP Fc 1000 Hz Q 2", 1000, rate), 0));
        CHECK(is(level("Preamp: -6.5 dB\npreamp: +0.5", 1000, rate), -6));
    }
    CHECK(is(level(file, 20), -6.2 + 5.5 + level("Filter: ON LSC Fc 105 Hz Gain 5.5 dB Q 0.70", 20) - 5.5)); // they add up
    CHECK(std::abs(level(file, 2150) - (-6.2 - 4.3)) < 0.2);
    CHECK(is(level("Filter: ON PK Fc 1000 Hz Gain 6 dB BW Oct 1", 700), level("Filter: ON PK Fc 1000 Hz Gain 6 dB Q 1.4142", 700)));
    CHECK(is(level("Filter: ON PK Fc 30000 Hz Gain 20 dB Q 1", 1000, 44100), 0) && is(level("Filter: ON LSC Fc 30000 Hz Gain 6 dB Q 0.7", 100, 44100), 6)); // above what the file has

    const auto wrong = [&](const std::string& text, const std::string& says) { const auto w = p.problem(with(text)); if (w.find(says) == w.npos) std::printf("%s: %s\n", text.c_str(), w.c_str()); return w.find(says) != w.npos; };
    CHECK(wrong("GraphicEQ: 20 -1; 30 -2", "ParametricEQ.txt") && wrong("Preamp: 1\n\nFilter 1: ON PK Gain 1 dB Q 1", "Line 3") && wrong("Channel: L", "channel:"));
    CHECK(wrong("Filter 1: ON PK Fc 100 Hz Q 1", "gain") && wrong("Filter 1: ON PK Fc 100 Hz Gain 2 dB", "Q") && wrong("Filter 1: ON XX Fc 100", "xx") && wrong("Filter 1:", "ON"));
    CHECK(wrong("Preamp: nan dB", "range") && wrong("Preamp: a dB", "number") && wrong("Filter 1: ON PK Fc 0 Hz Gain 2 dB Q 1", "range") && wrong("Filter 1: ON PK Fc 100 Hz Gain 1e9 dB Q 1", "range") && wrong("Filter", "filter"));

    // A change is smooth, and one that makes no sense is not taken
    const auto dsp = p.make(with(""));
    const Samples tone = sine(100, 48000, 1, 0.1, 0.5);
    Samples out = run(*dsp, tone, 48000, 1, false, 0);
    for (auto* text : {"Preamp: -20 dB\nFilter: ON PK Fc 100 Hz Gain -5 dB Q 1", "rubbish", ""}) {
        dsp->set(with(text));
        const Samples more = run(*dsp, tone, 48000, 1, false, 0);
        out.insert(out.end(), more.begin(), more.end());
    }
    double step = 0;
    for (size_t i = 1; i < out.size(); ++i) step = std::max(step, std::abs(out[i] - out[i - 1]));
    CHECK(step < 0.5 * 2 * 3.1416 * 100 / 48000 * 1.2);
    CHECK(loudness(Samples(out.begin() + 9600, out.begin() + 14400)) < -30 && std::abs(loudness(Samples(out.end() - 2400, out.end())) - loudness(tone)) < 0.1);
}

} // namespace lv::native
