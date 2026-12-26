#include "check.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <unistd.h>

namespace lv::native {

Samples noise(size_t count, unsigned seed) {
    std::mt19937 r(seed);
    Samples s(count);
    for (double& v : s) v = double(r()) / 4294967296.0 - 0.5;
    return s;
}
Samples sine(double frequency, uint32_t rate, uint32_t channels, double seconds, double level) {
    Samples s(size_t(seconds * rate) * channels);
    for (size_t i = 0; i < s.size(); ++i) s[i] = level * std::sin(2 * 3.14159265358979323846 * frequency * double(i / channels) / rate);
    return s;
}
double loudness(const Samples& s, size_t from) {
    double sum = 0;
    for (size_t i = from; i < s.size(); ++i) sum += s[i] * s[i];
    return 10 * std::log10(sum / double(s.size() - from) + 1e-300);
}
static double run(Dsp& dsp, const Samples& in, uint32_t rate, uint32_t channels, bool pieces, uint32_t flags, Samples& out, bool keepsLength) {
    double given = 0, latency = 0;
    size_t size = 1;
    for (size_t at = 0;;) {
        size = pieces ? size * 7 % 5003 + 1 : in.size();
        const size_t end = std::min(in.size(), at + size * channels);
        const bool last = end == in.size();
        const auto r = dsp.process({{rate, channels, 0, Samples(in.begin() + long(at), in.begin() + long(end))}}, last ? flags : 0);
        for (auto& c : r.chunks) {
            CHECK(c.rate && c.channels && c.samples.size() % c.channels == 0);
            for (double v : c.samples) CHECK(std::isfinite(v));
            out.insert(out.end(), c.samples.begin(), c.samples.end());
            given += double(c.frames()) / c.rate;
        }
        CHECK(r.latency >= 0);
        latency = r.latency;
        // Positions that the user sees depend on this: latency is how much it holds back
        if (keepsLength) CHECK(std::abs(given + latency - double(end / channels) / rate) < 2e-3);
        if (last) return given;
        at = end;
    }
}
Samples run(Dsp& dsp, const Samples& in, uint32_t rate, uint32_t channels, bool pieces, uint32_t flags) {
    Samples out;
    run(dsp, in, rate, channels, pieces, flags, out, false);
    return out;
}

static std::string folder() {
    static const std::string path = (std::filesystem::temp_directory_path() / ("native-" + std::to_string(getpid()))).string();
    static const struct Tidy { Tidy() { std::filesystem::create_directories(path); std::atexit([] { std::error_code e; std::filesystem::remove_all(path, e); }); } } tidy;
    return path;
}
std::string temporary(const std::string& name, const std::string& content) {
    const std::string path = folder() + "/" + name;
    std::ofstream(path, std::ios::binary) << content;
    return path;
}

static Samples readAll(audio::Source& s, const audio::Format& format) {
    Samples out;
    for (audio::Block b; s.read(b); b = {}) {
        CHECK(b.frames() && b.samples.size() % b.format.channels == 0 && b.format.sameStream(format));
        out.insert(out.end(), b.samples.begin(), b.samples.end());
        CHECK(out.size() < size_t(1) << 28); // it has to end
    }
    audio::Block after;
    CHECK(!s.read(after)); // and stay there
    return out;
}
void checkDecoder(const DecoderPlugin& plugin, const std::string& path, const audio::Format& format, const Samples& samples, double allowed) {
    const auto same = [&](const Samples& a, size_t from) {
        if (a.size() != samples.size() - from) return false;
        for (size_t i = 0; i < a.size(); ++i) if (!(std::abs(a[i] - samples[from + i]) <= allowed)) return false;
        return true;
    };
    const size_t frames = samples.size() / format.channels;
    const auto s = plugin.open({path});
    CHECK(s->info().format.sameStream(format) && s->info().format.bits == format.bits && !s->info().codec.empty() && s->info().subsongs >= 1);
    CHECK(s->info().format.mask); // audio::defaultMask() if the file does not say
    CHECK(std::abs(s->info().length - double(frames) / format.rate) < 0.05);
    CHECK(same(readAll(*s, format), 0));
    if (s->info().canSeek) {
        for (size_t at : {frames / 2, size_t(0), size_t(1), frames - 1, frames / 3}) {
            s->seek(double(at) / format.rate);
            CHECK(same(readAll(*s, format), at * format.channels));
        }
        s->seek(double(frames) / format.rate + 10);
        CHECK(readAll(*s, format).empty());
    }
    // Whatever is wrong with a file, it is refused with an exception, or played as far as it goes
    std::ifstream in(path, std::ios::binary);
    const std::string good((std::istreambuf_iterator<char>(in)), {});
    const std::string end = std::filesystem::path(path).extension().string();
    std::mt19937 random(1);
    for (int i = 0; i < 300; ++i) {
        std::string bad = good;
        if (i % 3 == 0) bad.resize(random() % (i % 2 ? std::min<size_t>(good.size(), 200) : good.size()));
        else for (int n = 0; n <= i % 5; ++n) bad[random() % (i % 2 ? std::min<size_t>(good.size(), 100) : good.size())] = char(random());
        const auto file = temporary("damaged" + end, bad);
        try {
            const auto d = plugin.open({file});
            CHECK(d->info().format.rate && d->info().format.channels && std::isfinite(d->info().length));
            size_t read = 0;
            audio::Block b;
            while (read < size_t(1) << 22 && d->read(b)) { CHECK(b.frames()); for (double v : b.samples) CHECK(std::isfinite(v)); read += b.samples.size(); b = {}; }
            if (d->info().canSeek) { d->seek(d->info().length / 2); b = {}; d->read(b); }
        } catch (const std::runtime_error&) {}
    }
    try { plugin.open({folder() + "/none" + end}); CHECK(!"a missing file must throw"); } catch (const audio::Error&) {}
}

#if PLUGIN_IS_DSP
DspPlugin PLUGIN();

static void shared() {
    const DspPlugin p = PLUGIN();
    CHECK(!p.name.empty() && !p.about.empty() && p.make);
    std::map<std::string, int> ids;
    for (auto& s : p.settings) {
        CHECK(!s.id.empty() && !s.label.empty() && s.id.find_first_of("=\n\\") == s.id.npos && ++ids[s.id] == 1);
        if (s.kind == Setting::Kind::Number) CHECK(s.least < s.most && s.step > 0);
    }
    const Settings usual(p.settings);
    CHECK(Settings::from(usual.preset(), p.settings) == usual);
    CHECK(Settings::from({}, p.settings) == usual && Settings::from({0, 255, '=', '\n', '\\'}, p.settings) == usual);
    CHECK(!p.problem || p.problem(usual).empty());

    // The usual settings, and each number at both of its ends
    std::vector<Settings> all{usual};
    for (auto& s : p.settings) {
        const auto with = [&](const std::string& v) { auto x = usual; x.set(s, v); all.push_back(x); };
        if (s.kind == Setting::Kind::Number) for (double v : {s.least, s.most}) { auto x = usual; x.set(s, v); all.push_back(x); }
        for (auto& c : s.choices) with(c);
        if (s.kind == Setting::Kind::Switch) { with("0"); with("1"); }
    }
    for (auto& settings : all)
        for (const auto& [rate, channels] : {std::pair{44100u, 2u}, {96000u, 1u}, {8000u, 6u}, {192000u, 2u}}) {
            const Samples in = noise(size_t(rate / 4) * channels);
            const auto dsp = p.make(settings);
            CHECK(dsp);
            Samples whole, pieces, again;
            run(*dsp, in, rate, channels, false, bridge::kEndOfTrack | bridge::kFlush, whole, p.keepsLength);
            const auto other = p.make(settings);
            run(*other, in, rate, channels, true, bridge::kEndOfTrack | bridge::kFlush, pieces, p.keepsLength);
            CHECK(whole.size() == pieces.size()); // however the audio is cut up
            for (size_t i = 0; i < whole.size(); ++i) CHECK(std::abs(whole[i] - pieces[i]) < 1e-9);
            if (p.keepsLength) CHECK(whole.size() / 1 >= 1);
            other->reset(); // nothing is left of what came before
            run(*other, in, rate, channels, false, bridge::kEndOfTrack | bridge::kFlush, again, p.keepsLength);
            CHECK(whole.size() == again.size());
            for (size_t i = 0; i < whole.size(); ++i) CHECK(std::abs(whole[i] - again[i]) < 1e-9);
        }
    { // Nothing to do, and a change of format in the middle
        const auto dsp = p.make(usual);
        dsp->process({}, 0);
        dsp->process({}, bridge::kFlush);
        dsp->process({{44100, 2, 3, {}}}, 0);
        for (auto [rate, channels] : {std::pair{44100u, 2u}, {48000u, 1u}, {44100u, 2u}, {44100u, 8u}}) run(*dsp, noise(5000 * channels), rate, channels, true, bridge::kEndOfTrack);
        dsp->process({}, bridge::kFlush);
    }
    { // Settings change while it runs
        const auto dsp = p.make(usual);
        std::atomic<bool> stop{false};
        std::thread other([&] { for (size_t i = 0; !stop; ++i) { dsp->set(all[i % all.size()]); std::this_thread::sleep_for(std::chrono::microseconds(200)); } });
        run(*dsp, noise(44100 * 2 * 3), 44100, 2, true);
        stop = true;
        other.join();
    }
    const auto dsp = p.make(usual);
    const Samples in = noise(192000 * 2 * 2);
    const auto start = std::chrono::steady_clock::now();
    run(*dsp, in, 192000, 2);
    std::printf("%s: %.0f times real time at 192 kHz\n", p.name.c_str(), 2 / std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
}
#else
DecoderPlugin PLUGIN();

static void shared() {
    const DecoderPlugin p = PLUGIN();
    CHECK(!p.name.empty() && !p.about.empty() && p.open && !p.extensions.empty());
    for (auto& e : p.extensions) for (char c : e) CHECK((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '_');
}
#endif

} // namespace lv::native

int main() {
    lv::native::shared();
    lv::native::ownTests();
}
