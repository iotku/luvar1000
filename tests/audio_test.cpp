#include "audio/cue.h"
#include "audio/equalizer.h"
#include "audio/loudness.h"
#include "audio/ogg_songs.h"
#include "audio/player.h"
#include "audio/resampler_dsp.h"
#include "audio/ring_output.h"
#include "audio/standard_dsps.h"
#include "check.h"
#include "registry.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}
#include <source_location>
#include <fstream>
namespace lv::native { DecoderPlugin decoder_template(); }

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

namespace bridge = lv::bridge;
using namespace lv::audio;
using namespace std::chrono_literals;
using Samples = std::vector<double>;

static std::string g_dir;

static Samples noise(size_t count, uint32_t bits, unsigned seed) {
    std::mt19937 random(seed);
    Samples s(count);
    for (double& v : s) v = double(int32_t(random()) >> (32 - bits)) / std::ldexp(1.0, int(bits) - 1);
    return s;
}

static std::string wav(const std::string& name, const Samples& s, uint32_t rate, uint32_t channels, uint32_t bits) {
    std::string d;
    auto put = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) d += char(v >> 8 * i); };
    const uint32_t width = bits / 8, size = uint32_t(s.size()) * width;
    d += "RIFF"; put(36 + size, 4); d += "WAVEfmt "; put(16, 4); put(1, 2); put(channels, 2); put(rate, 4);
    put(rate * channels * width, 4); put(channels * width, 2); put(bits, 2); d += "data"; put(size, 4);
    for (double v : s) put(uint32_t(int32_t(std::lround(v * std::ldexp(1.0, int(bits) - 1)))), int(width));
    const std::string path = g_dir + "/" + name;
    std::ofstream(path, std::ios::binary) << d;
    return path;
}

static Samples readAll(Source& s) {
    Samples all;
    for (Block b; s.read(b);) all.insert(all.end(), b.samples.begin(), b.samples.end());
    return all;
}

// Records what a device would receive. speed 0 takes audio at once; otherwise times real time.
struct Record { std::mutex mutex; Samples samples; std::vector<Format> opened; int drains = 0, drops = 0, pauses = 0; };
class Recorder : public Output {
    std::shared_ptr<Record> r_;
    double speed_;
    bool canPause_;
    uint32_t refused_, only_, rate_ = 0; // only: the one rate it has, if any
    bool dop_ = true;

public:
    Recorder(std::shared_ptr<Record> r, double speed = 0, bool canPause = true, uint32_t refused = 0, uint32_t only = 0)
        : r_(std::move(r)), speed_(speed), canPause_(canPause), refused_(refused), only_(only) {}
    void noDsd() { dop_ = false; }
    Format open(const Format& wanted) override {
        Format f = wanted;
        if (only_) f.rate = only_;
        if (f.rate == refused_ || (f.dop && !dop_)) throw CannotPlay("rate refused");
        std::lock_guard l(r_->mutex);
        r_->opened.push_back(f);
        rate_ = f.rate;
        return f;
    }
    void write(const Block& b) override {
        CHECK(b.format.rate == rate_);
        if (speed_ > 0) std::this_thread::sleep_for(std::chrono::duration<double>(b.seconds() / speed_));
        std::lock_guard l(r_->mutex);
        r_->samples.insert(r_->samples.end(), b.samples.begin(), b.samples.end());
    }
    void drain() override { std::lock_guard l(r_->mutex); ++r_->drains; }
    void drop() override { std::lock_guard l(r_->mutex); ++r_->drops; }
    bool pause(bool) override { std::lock_guard l(r_->mutex); if (canPause_) ++r_->pauses; return canPause_; }
    double delay() override { return 0; }
    std::vector<Condition> conditions(const Format&) const override { return {}; }
    std::string description() const override { return "recorder"; }
};

template <class F> static void eventually(F f, std::source_location from = std::source_location::current()) {
    for (int i = 0; i < 1000; ++i) { if (f()) return; std::this_thread::sleep_for(10ms); }
    std::fprintf(stderr, "waited in line %u\n", unsigned(from.line()));
    CHECK(!"timed out");
}

static void samples() {
    Quantiser q;
    std::vector<int32_t> out;
    for (uint32_t bits : {16u, 24u, 32u}) {
        Block b{{48000, 1, 4, bits, false}, noise(10000, bits, bits)};
        b.samples.insert(b.samples.end(), {-1.0, 0.0, 1 - std::ldexp(1.0, 1 - int(bits))});
        for (uint32_t device : {16u, 24u, 32u}) {
            if (device < bits) continue;
            q.convert(b, device, out);
            for (size_t i = 0; i < out.size(); ++i) CHECK(out[i] == int32_t(b.samples[i] * 2147483648.0));
        }
    }
    // Losing precision dithers: a level below one 16-bit step survives on average.
    Block quiet{{48000, 1, 4, 24, false}, Samples(200000, 0.25 / 32768)};
    q.convert(quiet, 16, out);
    double sum = 0;
    for (int32_t v : out) { CHECK(std::abs(v >> 16) <= 1); sum += v >> 16; }
    CHECK(std::abs(sum / double(out.size()) - 0.25) < 0.02);
    Block loud{{48000, 1, 4, 0, false}, {2.0, -2.0, NAN}};
    q.convert(loud, 16, out);
    CHECK(out[0] == 0x7FFF0000 && out[1] == INT32_MIN && out[2] == 0);

    const Format dsd{176400, 2, 3, 24, true};
    Block s = silence(dsd, 3, {}), more = silence(dsd, 2, s);
    q.convert(s, 32, out);
    CHECK(uint32_t(out[0]) == 0xFA696900 && uint32_t(out[1]) == 0xFA696900 && uint32_t(out[2]) == 0x05696900 && uint32_t(out[4]) == 0xFA696900);
    q.convert(more, 24, out);
    CHECK(uint32_t(out[0]) == 0x05696900 && uint32_t(out[2]) == 0xFA696900);
}

static void files() {
    for (uint32_t bits : {16u, 24u, 32u}) {
        const Samples s = noise(50000 * 2, bits, 5);
        auto f = openNative({wav("exact.wav", s, 44100, 2, bits), 0});
        CHECK((f->info().format == Format{44100, 2, 3, bits, false}) && f->info().canSeek);
        CHECK(std::abs(f->info().length - 50000 / 44100.0) < 1e-3);
        CHECK(readAll(*f) == s);
        for (size_t frame : {size_t(12345), size_t(1), size_t(0), size_t(49999)}) { // also after the end
            f->seek(double(frame) / 44100);
            CHECK(readAll(*f) == Samples(s.begin() + long(frame * 2), s.end()));
        }
    }
    auto six = openNative({wav("six.wav", noise(600, 16, 1), 48000, 6, 16), 0});
    CHECK(six->info().format.channels == 6 && six->info().format.mask);
    CHECK_THROWS(openNative({g_dir + "/missing.wav", 0}), Error);
    std::ofstream(g_dir + "/junk.wav") << "not audio at all";
    CHECK_THROWS(openNative({g_dir + "/junk.wav", 0}), Error);
}


static void gapless() {
    std::vector<Track> queue;
    Samples all;
    for (unsigned i = 0; i < 5; ++i) { // odd lengths, some shorter than a device write
        const Samples s = noise((i == 2 ? 101 : 30001 + i * 777) * 2, 16, i);
        queue.push_back({wav("part" + std::to_string(i) + ".wav", s, 44100, 2, 16), 0});
        all.insert(all.end(), s.begin(), s.end());
    }
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r));
    p.play(queue);
    p.wait();
    CHECK(p.status().errors.empty() && p.status().bitPerfect);
    std::lock_guard l(r->mutex);
    CHECK(r->samples == all && r->opened.size() == 1 && r->drains == 1);
}

// Stands in for the DSPs. May hold back some of the sound, as those do that look ahead
struct Amplifier : bridge::Processor {
    explicit Amplifier(double g = 1, size_t held = 0) : gain(g), hold(held) {}
    std::atomic<double> gain;
    const size_t hold; // samples
    std::atomic<int> resets{0}, ends{0}, flushes{0};
    bridge::Chunk kept;
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t flags) override {
        ends += (flags & bridge::kEndOfTrack) != 0;
        flushes += (flags & bridge::kFlush) != 0;
        bridge::ProcessResult r{0, {}};
        for (auto c : in) {
            for (auto& s : c.samples) s *= gain;
            c.samples.insert(c.samples.begin(), kept.samples.begin(), kept.samples.end());
            kept = c;
            const size_t out = c.samples.size() - std::min(hold, c.samples.size());
            kept.samples.erase(kept.samples.begin(), kept.samples.begin() + long(out));
            c.samples.resize(out);
            if (out) r.chunks.push_back(std::move(c));
        }
        if ((flags & bridge::kFlush) && !kept.samples.empty()) r.chunks.push_back(std::exchange(kept, {}));
        if (!kept.samples.empty()) r.latency = double(kept.frames()) / kept.rate;
        return r;
    }
    void reset() override { ++resets; kept = {}; }
};

// DSD64: the bytes in the order of time, for two channels
static std::string dsdFile(const char* name, const std::vector<uint8_t>& raw, bool dff) {
    std::string f;
    const auto put = [&](uint64_t v, int bytes) { for (int i = 0; i < bytes; ++i) f += char(v >> 8 * (dff ? bytes - 1 - i : i)); };
    const size_t each = raw.size() / 2;
    if (dff) {
        f = "FRM8"; put(4 + 16 + 72 + 12 + raw.size(), 8); f += "DSD ";
        f += "FVER"; put(4, 8); put(0x01050000, 4);
        f += "PROP"; put(60, 8); f += "SND ";
        f += "FS  "; put(4, 8); put(2822400, 4);
        f += "CHNL"; put(10, 8); put(2, 2); f += "SLFTSRGT";
        f += "CMPR"; put(6, 8); f += "DSD "; f += char(1); f += 'x';
        f += "DSD "; put(raw.size(), 8);
        f.append(raw.begin(), raw.end());
    } else {
        constexpr size_t kBlock = 4096;
        const size_t blocks = (each + kBlock - 1) / kBlock;
        f = "DSD "; put(28, 8); put(28 + 52 + 12 + blocks * 2 * kBlock, 8); put(0, 8);
        f += "fmt "; put(52, 8);
        for (const unsigned v : {1u, 0u, 2u, 2u, 2822400u, 1u}) put(v, 4);
        put(each * 8, 8); put(kBlock, 4); put(0, 4);
        f += "data"; put(12 + blocks * 2 * kBlock, 8);
        for (size_t b = 0; b < blocks; ++b)
            for (size_t c = 0; c < 2; ++c)
                for (size_t i = b * kBlock; i < (b + 1) * kBlock; ++i) {
                    const uint8_t in = i < each ? raw[i * 2 + c] : 0;
                    uint8_t out = 0;
                    for (int n = 0; n < 8; ++n) out = uint8_t(out | (in >> n & 1) << (7 - n));
                    f += char(out);
                }
    }
    const std::string path = g_dir + "/" + name;
    std::ofstream(path, std::ios::binary) << f;
    return path;
}
static void dsd() {
    constexpr size_t kEach = 105842; // bytes of a channel: 0.3 s, which does not fill the last block
    std::vector<uint8_t> raw(kEach * 2);
    uint32_t r = 1;
    for (auto& b : raw) b = uint8_t((r = r * 1664525 + 1013904223) >> 24);
    const auto bytes = [](const Samples& s) { // what a DAC finds in it, once the markers are right
        std::vector<uint8_t> out;
        uint32_t last = 0;
        for (size_t i = 0; i + 1 < s.size(); i += 2) {
            const auto a = uint32_t(int32_t(s[i] * 8388608)), b = uint32_t(int32_t(s[i + 1] * 8388608)), marker = a >> 16 & 0xFF;
            CHECK(marker == (b >> 16 & 0xFF) && (marker == 0x05 || marker == 0xFA) && marker != last);
            last = marker;
            for (const uint32_t v : {a >> 8, b >> 8, a, b}) out.push_back(uint8_t(v));
        }
        return out;
    };
    const auto all = [](Source& s) { Samples out; Block b; while (s.read(b)) out.insert(out.end(), b.samples.begin(), b.samples.end()); return out; };
    for (const bool dff : {false, true}) {
        Track t{dsdFile(dff ? "a.dff" : "a.dsf", raw, dff)};
        CHECK(!openNative(t)->info().format.dop && !openNative(t)->info().format.bits); // as PCM, unless asked
        t.dsd = true;
        auto s = openNative(t);
        const Format wanted{176400, 2, 3, 24, true};
        CHECK(s->info().format == wanted && std::abs(s->info().length - kEach / 352800.0) < 0.01);
        CHECK(bytes(all(*s)) == raw);
        for (const size_t frame : {40001, 3, 0, 52000}) { // also back, and after the end
            s->seek(double(frame) / 176400);
            CHECK(bytes(all(*s)) == std::vector<uint8_t>(raw.begin() + long(frame * 4), raw.end()));
        }
        // To a device that takes it, and nothing changes it; and to one that does not, where it is converted
        const auto opener = [](Track w) { w.dsd = !w.pcm; return openNative(w); };
        auto record = std::make_shared<Record>();
        {
            Player p(opener, std::make_unique<Recorder>(record), std::make_shared<Amplifier>());
            p.setGain(-6);
            p.play({t}, 0);
            eventually([&] { return p.status().state == Player::State::Stopped; });
            CHECK(p.status().errors.empty() && record->opened.size() == 1 && record->opened[0].dop);
            const auto got = bytes(record->samples);
            CHECK(got.size() >= raw.size() && std::equal(raw.begin(), raw.end(), got.begin()));
        }
        record = std::make_shared<Record>();
        auto out = std::make_unique<Recorder>(record);
        out->noDsd();
        Player p(opener, std::move(out));
        p.play({t, t}, 0);
        eventually([&] { return p.status().state == Player::State::Stopped; });
        CHECK(p.status().errors.empty() && record->opened.size() == 1 && record->opened[0].rate == 352800 && !record->opened[0].dop);
        CHECK(record->samples.size() / 4 >= kEach - 8 && record->samples.size() / 4 <= kEach + 4096); // both
    }
}

static void dsps() {
    const Samples a = noise(44100 * 2 * 2, 16, 1), b = noise(30000 * 2, 16, 2);
    const std::vector<Track> queue{{wav("a.wav", a, 44100, 2, 16), 0}, {wav("b.wav", b, 44100, 2, 16), 0}};
    for (const bool adjusting : {false, true}) { // all of it arrives, in order
        auto r = std::make_shared<Record>();
        auto chain = std::make_shared<Amplifier>();
        Player p(openNative, std::make_unique<Recorder>(r), chain);
        p.setAdjusting(adjusting);
        p.play(queue);
        p.wait();
        Samples all = a;
        all.insert(all.end(), b.begin(), b.end());
        std::lock_guard l(r->mutex);
        CHECK(r->samples == all && r->opened.size() == 1 && r->drains == 1);
        CHECK(chain->resets == 1 && chain->ends == 2 && chain->flushes == 1);
    }
    // A change is heard once what was processed before it has been played
    const std::vector<Track> steady{{wav("steady.wav", Samples(44100 * 2 * 8, 0.5), 44100, 2, 16), 0}};
    auto r = std::make_shared<Record>();
    auto chain = std::make_shared<Amplifier>();
    Player p(openNative, std::make_unique<Recorder>(r, 1), chain);
    p.play(steady);
    const auto last = [&] { std::lock_guard l(r->mutex); return r->samples.empty() ? 0.0 : r->samples.back(); };
    const auto change = [&](double gain) {
        const double from = p.status().position;
        chain->gain = gain;
        eventually([&] { return last() == 0.5 * gain; });
        return p.status().position - from;
    };
    eventually([&] { return p.status().position > 0.3 && p.status().buffered > 1.7; });
    p.setAdjusting(true);
    eventually([&] { return p.status().position > 2.6; });
    CHECK(p.status().buffered > 1.5); // decoded, though not processed
    const double soon = change(0.5);
    p.setAdjusting(false);
    eventually([&] { return p.status().position > 3.8; });
    const double late = change(0.25);
    if (soon >= 0.6 || late <= 1.2) std::printf("heard after %.2f and %.2f s\n", soon, late);
    CHECK(soon < 0.6 && late > 1.2);
    CHECK(chain->resets == 1 && r->drops <= 1); // without starting again
}

// Other DSPs or another ReplayGain take over from what is not heard yet: nothing is lost, repeated or read again
static void changingDsps() {
    const std::vector<Samples> parts{noise(50000 * 2, 16, 1), noise(3000 * 2, 16, 2), noise(60000 * 2, 16, 3)};
    Samples all;
    std::vector<Track> queue;
    for (size_t i = 0; i < parts.size(); ++i) {
        queue.push_back({wav("part" + std::to_string(i) + ".wav", parts[i], 44100, 2, 16), 0});
        all.insert(all.end(), parts[i].begin(), parts[i].end());
    }
    for (const size_t hold : {0, 700, 9000}) {
        auto r = std::make_shared<Record>();
        std::atomic<int> opened{0};
        Player p([&](const Track& t) { ++opened; return openNative(t); }, std::make_unique<Recorder>(r, 2), std::make_shared<Amplifier>(1, hold));
        p.play(queue);
        int changes = 0;
        for (; p.status().state != Player::State::Stopped; ++changes) {
            std::this_thread::sleep_for(std::chrono::milliseconds(7 + changes * 13 % 40));
            if (changes % 4 == 3) p.setReplayGain({ReplayGainMode::Use::Track, 0, changes % 8 == 3 ? -20 * std::log10(2.0) : 0});
            else if (changes % 4 == 2) p.setChain(nullptr);
            else p.setChain(std::make_shared<Amplifier>(changes % 3 ? 1 : 0.5, hold));
        }
        std::lock_guard l(r->mutex);
        CHECK(changes > 10 && opened == 3 && r->drops <= 2 && r->opened.size() == 1);
        if (r->samples.size() != all.size()) {
            size_t i = 0;
            const auto fits = [&](size_t at) { for (const double g : {1.0, 0.5, 0.25}) if (std::fabs(r->samples[at] - all[at] * g) < 1e-9) return true; return false; };
            while (i < std::min(r->samples.size(), all.size()) && fits(i)) ++i;
            std::printf("holding %zu: %zu samples instead of %zu, from %zu on\n", hold, r->samples.size(), all.size(), i);
        }
        CHECK(r->samples.size() == all.size());
        for (size_t i = 0; i < all.size(); ++i) {
            bool fits = false;
            for (const double g : {1.0, 0.5, 0.25}) fits |= std::fabs(r->samples[i] - all[i] * g) < 1e-9;
            if (!fits) std::printf("holding %zu: sample %zu\n", hold, i);
            CHECK(fits);
        }
    }
    // While what comes from a server is waited for
    {
        auto r = std::make_shared<Record>();
        struct Slow : Source {
            std::unique_ptr<Source> s;
            const TrackInfo& info() const override { return s->info(); }
            bool read(Block& b) override { std::this_thread::sleep_for(20ms); return s->read(b); }
            void seek(double to) override { s->seek(to); }
        };
        const std::string file = queue[0].path;
        Player p([&](const Track&) { auto s = std::make_unique<Slow>(); s->s = openNative({file}); return s; }, std::make_unique<Recorder>(r, 1), nullptr);
        p.play({{"fake://slow", 0}, {"fake://slow", 0}});
        while (p.status().state != Player::State::Stopped) { p.setChain(std::make_shared<Amplifier>()); std::this_thread::sleep_for(3ms); }
        Samples twice = parts[0];
        twice.insert(twice.end(), parts[0].begin(), parts[0].end());
        std::lock_guard l(r->mutex);
        CHECK(r->samples == twice);
    }
    // From a server, which is slow to open and has much decoded ahead
    auto r = std::make_shared<Record>();
    const std::string file = wav("far.wav", Samples(44100 * 2 * 20, 0.5), 44100, 2, 16);
    std::atomic<int> opened{0};
    Player p([&](const Track&) { ++opened; std::this_thread::sleep_for(500ms); return openNative({file}); }, std::make_unique<Recorder>(r, 1), nullptr);
    p.play({{"fake://far", 0}});
    eventually([&] { return p.status().buffered > 9; });
    const auto heardAfter = [&](double level, auto change) {
        const auto from = std::chrono::steady_clock::now();
        change();
        eventually([&] { std::lock_guard l(r->mutex); return !r->samples.empty() && std::fabs(r->samples.back() - level) < 1e-9; });
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    };
    auto chain = std::make_shared<Amplifier>(0.5);
    CHECK(heardAfter(0.25, [&] { p.setChain(chain); }) < 0.3);
    p.setAdjusting(true);
    eventually([&] { return p.status().position > 3; });
    const double soon = heardAfter(0.125, [&] { chain->gain = 0.25; });
    // Not after the 9 s that were ready. The recorder sleeps instead of playing, which takes longer on some computers
    if (soon >= 1) std::printf("heard after %.2f s\n", soon);
    CHECK(soon < 1 && p.status().buffered > 8 && opened == 1);
}

// How much is read before it is heard, and how long a server may take, as set
static void ahead() {
    struct Kept : Source {
        std::unique_ptr<Source> s;
        TrackInfo i;
        explicit Kept(std::unique_ptr<Source> inner) : s(std::move(inner)), i(s->info()) { i.kept = true; }
        const TrackInfo& info() const override { return i; }
        bool read(Block& b) override { return s->read(b); }
        void seek(double to) override { s->seek(to); }
    };
    auto r = std::make_shared<Record>();
    const std::string file = wav("long.wav", Samples(44100 * 2 * 40, 0.5), 44100, 2, 16);
    Player p([&](const Track& t) -> std::unique_ptr<Source> {
        auto s = openNative({file});
        if (t.path == "fake://kept") return std::make_unique<Kept>(std::move(s));
        return s;
    }, std::make_unique<Recorder>(r, 1), nullptr);
    const auto rests = [&](double at) { // no more than that
        eventually([&] { return p.status().buffered > at - 0.5; });
        std::this_thread::sleep_for(300ms);
        CHECK(p.status().buffered < at + 0.5);
    };
    p.play({{file, 0}});
    rests(2);
    p.setAhead(12, 20);
    rests(12);
    p.play({{"fake://far", 0}});
    rests(20);
    p.setAhead(4, 20);
    p.play({{"fake://kept", 0}});
    rests(4);
    p.stop();

    { // Old infos_ and queue_ entries are pruned as tracks advance
        std::vector<Track> queue;
        std::vector<std::weak_ptr<int>> held;
        for (unsigned i = 0; i < 6; ++i) {
            Track t{wav("prune" + std::to_string(i) + ".wav", noise(44100 / 2 * 2, 16, i), 44100, 2, 16), 0};
            auto marker = std::make_shared<int>(int(i));
            held.push_back(marker);
            t.cancelled = [marker] { return !marker; };
            queue.push_back(std::move(t));
        }
        auto rec = std::make_shared<Record>();
        Player q(openNative, std::make_unique<Recorder>(rec));
        q.play({queue[0]}, 0, 0, true);
        for (size_t i = 1; i < queue.size(); ++i) {
            eventually([&] { return q.status().waiting; });
            CHECK(q.setNext(queue[i]));
        }
        eventually([&] { return q.status().waiting; });
        CHECK(q.setNext(std::nullopt));
        queue.clear();
        q.wait();
        CHECK(q.status().errors.empty() && q.status().track == 5);
        CHECK(q.infoCount() == 2);
        for (size_t i = 0; i < 4; ++i) CHECK(held[i].expired());
        CHECK(!held[4].expired() && !held[5].expired());
    }

    const int listening = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof a;
    CHECK(!bind(listening, reinterpret_cast<sockaddr*>(&a), size) && !listen(listening, 5) && !getsockname(listening, reinterpret_cast<sockaddr*>(&a), &size));
    Network n;
    n.proxy = "";
    n.patience = 1;
    setNetwork(n);
    const auto begun = std::chrono::steady_clock::now();
    CHECK_THROWS(openNative({"http://127.0.0.1:" + std::to_string(ntohs(a.sin_port)) + "/"}), Error);
    const auto took = std::chrono::steady_clock::now() - begun;
    CHECK(took > 900ms && took < 5s);
    close(listening);
}

static void controls() {
    const Samples a = noise(44100 * 2 * 3, 16, 1), b = noise(44100 * 2, 16, 2);
    const std::vector<Track> queue{{wav("a.wav", a, 44100, 2, 16), 0}, {wav("b.wav", b, 44100, 2, 16), 0}};
    for (int which = 0; which < 4; ++which) {
        const bool canPause = which % 2 == 0, withDsps = which >= 2;
        auto r = std::make_shared<Record>();
        const auto written = [&] { std::lock_guard l(r->mutex); return r->samples.size(); };
        Player p(openNative, std::make_unique<Recorder>(r, 2, canPause), withDsps ? std::make_shared<Amplifier>() : nullptr);
        p.play(queue);
        eventually([&] { return p.status().position > 0.3; });
        p.pause(true);
        std::this_thread::sleep_for(100ms);
        const size_t before = written();
        const double at = p.status().position;
        std::this_thread::sleep_for(200ms);
        CHECK(written() == before && p.status().position == at && p.status().state == Player::State::Paused);
        p.pause(false);
        eventually([&] { return written() > before + 20000; });
        { // nothing lost or repeated across the pause
            std::lock_guard l(r->mutex);
            CHECK(std::equal(r->samples.begin(), r->samples.end(), a.begin()));
        }

        p.pause(true);
        p.seek(2.5); // while paused
        std::this_thread::sleep_for(100ms);
        CHECK(p.status().state == Player::State::Paused && p.status().position == 2.5);
        { std::lock_guard l(r->mutex); r->samples.clear(); }
        p.pause(false);
        p.wait();
        Samples rest(a.begin() + long(2.5 * 44100) * 2, a.end());
        rest.insert(rest.end(), b.begin(), b.end());
        { std::lock_guard l(r->mutex); CHECK(r->samples == rest); r->samples.clear(); }

        p.play(queue);
        eventually([&] { return p.status().position > 0.1; });
        p.skipTo(1);
        eventually([&] { auto s = p.status(); return s.track == 1 && s.position > 0.1; });
        p.stop();
        CHECK(p.status().state == Player::State::Stopped);
        p.wait();
        p.play(queue, 1, 0.5); // start anywhere
        p.wait();
        std::lock_guard l(r->mutex);
        CHECK(std::equal(b.begin() + 22050 * 2, b.end(), r->samples.end() - 22050 * 2));
    }
    // Many jumps in a row must neither hang nor leave stale audio behind.
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r, 50));
    p.play(queue);
    for (int i = 0; i < 200; ++i) {
        if (i % 3 == 0) p.seek(i % 7 * 0.3); else if (i % 3 == 1) p.skipTo(size_t(i % 2)); else p.pause(i % 2);
        std::this_thread::sleep_for(std::chrono::milliseconds(i % 5));
    }
    p.pause(false);
    p.play(queue, 1);
    p.wait();
    std::lock_guard l(r->mutex);
    CHECK(std::equal(b.begin(), b.end(), r->samples.end() - long(b.size())));
}

static void formats() {
    const Samples a = noise(9999 * 2, 16, 1), b = noise(8888 * 2, 24, 2), c = noise(7777 * 2, 24, 3);
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r));
    p.play({{wav("f1.wav", a, 44100, 2, 16), 0}, {wav("f2.wav", b, 44100, 2, 24), 0}, {wav("f3.wav", c, 96000, 2, 24), 0}});
    p.wait();
    Samples all = a;
    all.insert(all.end(), b.begin(), b.end());
    all.insert(all.end(), c.begin(), c.end());
    std::lock_guard l(r->mutex);
    CHECK(r->samples == all);
    // A change of precision alone does not interrupt the device; a new rate must.
    CHECK(r->opened.size() == 2 && r->opened[1].rate == 96000 && r->drains == 2);
}

// 60 frames with a tone in one channel
static std::string ac3(int channels, int loud, const std::function<std::string(const std::string&)>& changed) {
    const AVCodec* encoder = avcodec_find_encoder_by_name("ac3");
    AVCodecContext* c = avcodec_alloc_context3(encoder);
    c->sample_rate = 48000;
    c->sample_fmt = AV_SAMPLE_FMT_FLTP;
    c->bit_rate = 640000; // far more than a tone needs, so frames end with room to spare
    c->time_base = {1, 48000};
    av_channel_layout_default(&c->ch_layout, channels);
    CHECK(avcodec_open2(c, encoder, nullptr) == 0);
    AVFrame* f = av_frame_alloc();
    f->nb_samples = c->frame_size;
    f->format = c->sample_fmt;
    CHECK(av_channel_layout_copy(&f->ch_layout, &c->ch_layout) == 0 && av_frame_get_buffer(f, 0) == 0);
    AVPacket* p = av_packet_alloc();
    std::string out;
    for (int n = 0; n < 60; ++n) {
        CHECK(av_frame_make_writable(f) == 0);
        for (int k = 0; k < channels; ++k) for (int i = 0; i < f->nb_samples; ++i) reinterpret_cast<float*>(f->extended_data[k])[i] = k != loud ? 0 : float(0.5 * std::sin(2 * M_PI * 1000 * (n * f->nb_samples + i) / 48000));
        f->pts = int64_t(n) * f->nb_samples;
        CHECK(avcodec_send_frame(c, f) == 0);
        while (avcodec_receive_packet(c, p) == 0) {
            out += changed({reinterpret_cast<const char*>(p->data), size_t(p->size)});
            av_packet_unref(p);
        }
    }
    av_packet_free(&p);
    av_frame_free(&f);
    avcodec_free_context(&c);
    return out;
}

// AC-3 that asks for a quarter of its level keeps it, unless it is to be heeded. FFmpeg's encoder never asks, so that is put into its frames
static void dynamics() {
    if (!avcodec_find_encoder_by_name("ac3")) return void(std::puts("skipped, as this FFmpeg cannot write AC-3"));
    const std::string plain = ac3(1, 0, [](const std::string& frame) { return frame; });
    const std::string asking = ac3(1, 0, [](const std::string& frame) {
        std::string bits;
        for (unsigned char b : frame) for (int i = 7; i >= 0; --i) bits += char('0' + (b >> i & 1));
        const size_t at = 67; // whether the first block has a gain: after the header of a mono frame and two flags
        CHECK(bits[at] == '0');
        bits.replace(at, 1, "111000000"); // it has: -12 dB
        bits.resize(frame.size() * 8);
        std::string other;
        for (size_t i = 0; i < bits.size(); i += 8) other += char(std::stoi(bits.substr(i, 8), nullptr, 2));
        uint16_t sum = 0; // so that the rest of the frame, with its sum, comes to 0
        for (size_t i = 2; i + 2 < other.size(); ++i) {
            sum = uint16_t(sum ^ uint16_t(uint8_t(other[i]) << 8));
            for (int k = 0; k < 8; ++k) sum = uint16_t(sum & 0x8000 ? sum << 1 ^ 0x8005 : sum << 1);
        }
        other[other.size() - 2] = char(sum >> 8);
        other[other.size() - 1] = char(sum & 255);
        return other;
    });
    const auto level = [](const std::string& name, const std::string& data) {
        std::ofstream(g_dir + "/" + name, std::ios::binary) << data;
        const Samples s = readAll(*openNative({g_dir + "/" + name}));
        CHECK(s.size() > 48000);
        double sum = 0;
        for (size_t i = 24000; i < 48000; ++i) sum += s[i] * s[i];
        return std::sqrt(sum / 24000);
    };
    const double usual = level("plain.ac3", plain), asked = level("asking.ac3", asking);
    std::printf("AC-3: %.4f, and %.4f where it asks for less\n", usual, asked);
    CHECK(std::abs(usual - 0.5 / std::sqrt(2)) < 0.01 && std::abs(asked - usual) < 0.001);
    setFfmpegOptions({"compression"});
    const double less = level("asking.ac3", asking);
    CHECK(std::abs(less - usual / 4) < 0.001 && std::abs(level("plain.ac3", plain) - usual) < 0.001);

    // Six channels, with a tone in the middle: it is on both sides of the stereo mix
    const std::string six = ac3(6, 2, [](const std::string& frame) { return frame; });
    std::ofstream(g_dir + "/six.ac3", std::ios::binary) << six;
    const auto open = [](const char* option) {
        setFfmpegOptions({option});
        auto s = openNative({g_dir + "/six.ac3"});
        Block b;
        for (int i = 0; i < 10; ++i) CHECK(s->read(b) && b.format.channels == s->info().format.channels && b.format.mask == s->info().format.mask);
        return b;
    };
    const Block all = open("none"), both = open("stereo");
    CHECK(all.format.channels == 6 && all.format.mask == 0x60F && both.format.channels == 2 && both.format.mask == 3 && both.frames() == all.frames());
    double sides = 0, apart = 0;
    for (size_t i = 0; i < both.frames(); ++i) { sides = std::max(sides, std::abs(both.samples[2 * i])); apart = std::max(apart, std::abs(both.samples[2 * i] - both.samples[2 * i + 1])); }
    CHECK(sides > 0.05 && apart < 0.001);
    setFfmpegOptions({});
}

static void errors() {
    const Samples a = noise(5000 * 2, 16, 1), b = noise(5000 * 2, 16, 2), high = noise(5000 * 2, 16, 3);
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r, 0, true, 96000));
    p.play({{wav("e1.wav", a, 44100, 2, 16), 0}, {g_dir + "/missing.wav", 0}, {wav("e2.wav", high, 96000, 2, 16), 0}, {wav("e3.wav", b, 44100, 2, 16), 0}});
    p.wait();
    CHECK(p.status().errors.size() == 2);
    Samples all = a;
    all.insert(all.end(), b.begin(), b.end());
    { std::lock_guard l(r->mutex); CHECK(r->samples == all); }
    p.play({{g_dir + "/missing.wav", 0}});
    p.wait();
    p.play({});
    p.wait();
}

// An output that works only while *on says so.
class Unreliable : public Recorder {
    std::shared_ptr<std::atomic<bool>> on_;

public:
    Unreliable(std::shared_ptr<Record> r, std::shared_ptr<std::atomic<bool>> on) : Recorder(std::move(r), 1), on_(std::move(on)) {}
    Format open(const Format& f) override { if (!*on_) throw Error("no server"); return Recorder::open(f); }
    void write(const Block& b) override { if (!*on_) throw Error("server gone"); Recorder::write(b); }
};

static void brokenOutputs() {
    const Samples a = noise(44100 * 2 * 2, 16, 1), b = noise(5000 * 2, 16, 2);
    auto r = std::make_shared<Record>();
    auto on = std::make_shared<std::atomic<bool>>(false);
    Player p(openNative, std::make_unique<Unreliable>(r, on));
    // Paused at the track instead of trying the others
    p.play({{wav("o1.wav", a, 44100, 2, 16), 0}, {wav("o2.wav", b, 44100, 2, 16), 0}}, 0, 0.5);
    eventually([&] { return !p.status().outputError.empty(); });
    std::this_thread::sleep_for(200ms);
    auto s = p.status();
    CHECK(s.outputError == "no server" && s.errors.empty() && s.state == Player::State::Paused && s.track == 0 && std::fabs(s.position - 0.5) < 0.001);
    // Trying again in vain tells it again
    p.pause(false);
    eventually([&] { return !p.status().outputError.empty(); });
    CHECK(p.status().state == Player::State::Paused && p.status().track == 0);
    // Goes on once it works, and stays where it was when it fails while playing
    *on = true;
    p.pause(false);
    eventually([&] { return p.status().position > 0.8; });
    *on = false;
    eventually([&] { return !p.status().outputError.empty(); });
    s = p.status();
    CHECK(s.outputError == "server gone" && s.state == Player::State::Paused && s.track == 0 && s.position > 0.7 && s.position < 1.5);
    *on = true;
    p.pause(false);
    p.wait();
    CHECK(p.status().outputError.empty() && p.status().errors.empty());
    { std::lock_guard l(r->mutex); CHECK(r->samples.size() > b.size() && std::equal(b.begin(), b.end(), r->samples.end() - long(b.size()))); }
}

static void gain() {
    const Samples a = noise(5000 * 2, 16, 1);
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r));
    p.setGain(-6);
    const Track file{wav("g.wav", a, 44100, 2, 16), 0};
    p.play({file});
    p.wait();
    CHECK(!p.status().bitPerfect && p.status().why == "volume is applied");
    { // With a file that holds no exact samples, that is the reason, whatever else there is
        struct Other : Source {
            std::unique_ptr<Source> source; TrackInfo i;
            Other(const Track& t, const std::string& codec) : source(openNative(t)), i(source->info()) { i.codec = codec; i.format.bits = 0; }
            const TrackInfo& info() const override { return i; }
            bool read(Block& b) override { const bool more = source->read(b); b.format.bits = 0; return more; }
            void seek(double s) override { source->seek(s); }
        };
        for (const auto& [codec, volume, why] : std::vector<std::tuple<std::string, double, std::string>>{{"mp3", 0, "the MP3 format is lossy"}, {"mp3float", -6, "the MP3 format is lossy"}, {"Vorbis", 0, "the Vorbis format is lossy"},
                                                 {"pcm_f32le", 0, "the file holds floating-point samples"}, {"dsd_lsbf", 0, "DSD is converted"}, {"MIDI", 0, "the decoder gives floating-point"}, {"MIDI", -6, "volume is applied"}}) {
            Player q([&, name = codec](const Track& t) { return std::make_unique<Other>(t, name); }, std::make_unique<Recorder>(std::make_shared<Record>()));
            q.setGain(volume);
            q.play({file});
            q.wait();
            const auto s = q.status();
            CHECK(!s.bitPerfect && s.why.rfind(why, 0) == 0 && !s.conditions.empty() && !s.conditions[0].met && s.conditions[0].what == "Lossless file");
        }
        // What is only processed is still a lossless file
        Player q(openNative, std::make_unique<Recorder>(std::make_shared<Record>()), std::make_shared<Amplifier>());
        q.play({file});
        q.wait();
        CHECK(!q.status().bitPerfect && q.status().why == "DSPs are active" && q.status().conditions[0].met);
    }
    std::lock_guard l(r->mutex);
    CHECK(r->samples.size() == a.size());
    for (size_t i = 0; i < a.size(); ++i) CHECK(std::abs(r->samples[i] - a[i] * std::pow(10, -0.3)) < 1e-12);
}

// The test signals of EBU Tech 3341, which any meter must measure within 0.1
static void loudness() {
    using Parts = std::vector<std::pair<std::vector<double>, double>>; // levels of each channel in dBFS, seconds
    const auto measure = [](const Parts& parts, uint32_t rate, uint32_t mask = 0) {
        Loudness l;
        size_t at = 0;
        for (auto& [levels, seconds] : parts) {
            Block b{{rate, uint32_t(levels.size()), mask, 0, false}, {}};
            for (size_t i = 0; i < size_t(seconds * rate); ++i, ++at) {
                for (const double level : levels) b.samples.push_back(std::pow(10, level / 20) * std::sin(2 * M_PI * 1000 * double(at) / rate));
                if (b.frames() == 777) { l.add(b); b.samples.clear(); }
            }
            if (b.frames()) l.add(b);
        }
        return l;
    };
    const auto is = [](double got, double wanted) { if (std::fabs(got - wanted) > 0.1) std::printf("%.2f LUFS, not %.2f\n", got, wanted); return std::fabs(got - wanted) <= 0.1; };
    const auto stereo = [](double level, double seconds) { return std::pair{std::vector{level, level}, seconds}; };
    for (const uint32_t rate : {8000u, 11025u, 44100u, 48000u, 96000u, 192000u}) {
        const Loudness l = measure({stereo(-23, 5)}, rate);
        CHECK(is(Loudness::of({&l}), -23) && std::fabs(l.peak() - std::pow(10, -23 / 20.0)) < 0.001);
    }
    const auto one = [&](const Parts& parts, uint32_t mask = 0) { const Loudness l = measure(parts, 48000, mask); return Loudness::of({&l}); };
    CHECK(is(one({stereo(-33, 5)}), -33));
    CHECK(is(one({stereo(-36, 10), stereo(-23, 60), stereo(-36, 10)}), -23));                                       // quiet parts do not count
    CHECK(is(one({stereo(-72, 10), stereo(-36, 10), stereo(-23, 60), stereo(-36, 10), stereo(-72, 10)}), -23));
    CHECK(is(one({stereo(-26, 20), stereo(-20, 20.1), stereo(-26, 20)}), -23));
    CHECK(is(one({{{-28, -28, -24, -30, -30}, 20}}, 0x37), -23) && is(one({{{-28, -28, -24, -30, -30}, 20}}, 0x607), -23)); // surround
    CHECK(is(one({{{-28, -28, -24, 0, -30, -30}, 20}}, 0x3f), -23));                                                       // without the bass channel
    // Together, tracks measure as if they were one
    const Loudness quiet = measure({stereo(-26, 20)}, 44100), loud = measure({stereo(-20, 20.1)}, 96000);
    CHECK(is(Loudness::of({&quiet, &loud, &quiet}), -23));
    { Loudness done = loud; done.finish(); CHECK(Loudness::of({&quiet, &done}) == Loudness::of({&quiet, &loud}) && done.peak() == loud.peak() && !done.empty()); }
    // Silence, nothing at all, and less than one window
    const Loudness silent = measure({stereo(-200, 2)}, 44100), brief = measure({stereo(-20, 0.2)}, 48000);
    CHECK(std::isnan(Loudness::of({&silent})) && std::isnan(Loudness::of({})) && replayGain(NAN) == 0 && replayGain(-23) == 5);
    CHECK(std::fabs(Loudness::of({&brief}) + 20) < 0.5);
    // Peaks between the samples: signals 15 to 19 of the same, which allow for 0.2 too much and 0.4 too little
    for (const uint32_t rate : {44100u, 48000u, 96000u, 192000u})
        for (const auto& [part, degrees, level, wanted] : {std::tuple{4, 0.0, 0.5, -6.0}, {4, 45.0, 0.5, -6.0}, {6, 60.0, 0.5, -6.0}, {8, 67.5, 0.5, -6.0}, {4, 45.0, 1.41, 3.0}}) {
            Block b{{rate, 2, 3, 0, false}, {}};
            Loudness exact(true), samples;
            for (size_t i = 0; i < rate; ++i) {
                const double fade = std::min(1.0, double(std::min<size_t>(i, rate - i)) / 1000);
                b.samples.push_back(0.1 * fade);
                b.samples.push_back(level * fade * std::sin(2 * M_PI * double(i) / part + degrees * M_PI / 180));
                if (b.frames() == 7 + i % 900) { exact.add(b); samples.add(b); b.samples.clear(); } // however it is cut
            }
            exact.add(b);
            samples.add(b);
            const double got = 20 * std::log10(exact.peak());
            if (rate < 192000) CHECK(got < wanted + 0.2 && got > wanted - 0.4);
            CHECK(exact.peak() >= samples.peak() && (rate < 192000 || exact.peak() == samples.peak()) && Loudness::of({&exact}) == Loudness::of({&samples}));
        }
    { // music that is cut has no more than its samples there, and what is too short is still measured
        Loudness cut(true);
        cut.add({{44100, 1, 4, 0, false}, std::vector<double>(500, 0.9)});
        Loudness few(true);
        few.add({{44100, 1, 4, 0, false}, {0.1, -0.7, 0.2}});
        CHECK(std::fabs(cut.peak() - 0.9) < 1e-9 && few.peak() == 0.7);
    }
    Loudness l = measure({stereo(-20, 1)}, 44100);
    for (const Format& f : {Format{48000, 2, 3, 16, false}, Format{44100, 1, 4, 16, false}, Format{44100, 2, 3, 24, true}}) {
        bool refused = false;
        try { l.add({f, Samples(f.channels)}); } catch (const Error&) { refused = true; }
        CHECK(refused);
    }
}

static void equalizer() {
    constexpr double pi = 3.14159265358979323846;
    const auto level = [&](Equalizer& e, double frequency, uint32_t rate, uint32_t channels = 1) { // in decibels, once it is steady
        bridge::Chunk c{rate, channels, 3, std::vector<double>(size_t(rate) * channels)};
        for (size_t i = 0; i < rate; ++i) for (uint32_t k = 0; k < channels; ++k) c.samples[i * channels + k] = 0.01 * std::sin(2 * pi * frequency * double(i) / rate);
        double in = 0, out = 0;
        const auto r = e.process({c});
        CHECK(r.latency == 0 && r.chunks.size() == 1 && r.chunks[0].samples.size() == c.samples.size());
        for (size_t i = c.samples.size() / 2; i < c.samples.size(); ++i) { in += c.samples[i] * c.samples[i]; out += r.chunks[0].samples[i] * r.chunks[0].samples[i]; }
        return 10 * std::log10(out / in);
    };
    const auto rising = [] { EqualizerBands b; for (size_t i = 0; i < b.kCount; ++i) b.gains[i] = int(i) - 8; return b; }();
    const auto wild = [] { EqualizerBands b; for (size_t i = 0; i < b.kCount; ++i) b.gains[i] = i % 3 ? -12 : 12; return b; }();
    const auto all = [] { EqualizerBands b; b.gains.fill(20); return b; }();
    const auto one = [] { EqualizerBands b; b.gains[8] = -20; return b; }();
    double worst = 0;
    for (const uint32_t rate : {44100u, 48000u, 96000u, 192000u}) for (auto& bands : {rising, wild, all, one}) for (size_t i = 0; i < bands.kCount; ++i) {
        Equalizer e(bands);
        worst = std::max(worst, std::abs(level(e, bands.kFrequencies[i], rate) - bands.gains[i]));
    }
    std::printf("furthest from what is set: %.3f dB\n", worst);
    CHECK(worst < 0.1);
    { // Between the bands it stays near them, and far away nothing happens
        Equalizer up(all), dip(one);
        double least = 99, most = -99;
        for (double f = 60; f < 19000; f *= 1.09) { const double l = level(up, f, 48000); least = std::min(least, l); most = std::max(most, l); }
        std::printf("all at 20 dB: %.1f to %.1f dB\n", least, most);
        CHECK(least > 17 && most < 23 && std::abs(level(dip, 110, 48000)) < 0.7 && std::abs(level(dip, 7000, 48000)) < 0.7);
    }
    { // Low rates leave out the bands they cannot have
        Equalizer e(all);
        CHECK(std::abs(level(e, 1200, 8000, 1) - 20) < 0.1);
    }
    { // Flat, it changes nothing at all; other settings fade in without a jump, and one that is as before is not one
        const auto a = noise(48000, 24, 1);
        Equalizer e;
        bridge::Chunk c{48000, 2, 3, {a.begin(), a.end()}};
        CHECK(e.process({c}).chunks[0].samples == c.samples);
        bridge::Chunk steady{48000, 1, 4, std::vector<double>(4800, 0.1)};
        Equalizer s;
        s.process({steady});
        double before = 0.1, jump = 0;
        for (int i = 0; i < 40; ++i) {
            EqualizerBands b;
            b.gains[0] = b.gains[1] = i % 21;
            s.set(b);
            const auto r = s.process({steady});
            for (double v : r.chunks[0].samples) { jump = std::max(jump, std::abs(v - before)); before = v; }
        }
        std::printf("largest step on a change: %.5f\n", jump);
        CHECK(jump < 0.001);
        s.set({});
        s.process({steady});
        CHECK(s.process({steady}).chunks[0].samples == steady.samples);
    }
    { // In pieces it is the same, and forgets when asked
        Equalizer a(wild), b(wild);
        const auto n = noise(9000, 24, 3);
        const bridge::Chunk whole{44100, 2, 3, {n.begin(), n.end()}};
        std::vector<double> pieces;
        for (size_t i = 0; i < whole.samples.size(); i += 600) {
            const auto r = b.process({{44100, 2, 3, {whole.samples.begin() + long(i), whole.samples.begin() + long(std::min(whole.samples.size(), i + 600))}}});
            pieces.insert(pieces.end(), r.chunks[0].samples.begin(), r.chunks[0].samples.end());
        }
        const auto first = a.process({whole}).chunks[0].samples;
        CHECK(first == pieces);
        CHECK(a.process({whole}).chunks[0].samples != first);
        a.reset();
        CHECK(a.process({whole}).chunks[0].samples == first);
        const auto begun = std::chrono::steady_clock::now();
        const bridge::Chunk big{192000, 2, 3, std::vector<double>(384000 * 5, 0.1)};
        a.process({big});
        std::printf("5 s at 192 kHz take %.1f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
    }
    CHECK(EqualizerBands::from(wild.preset()) == wild && EqualizerBands::from({1, 2}).flat() && EqualizerBands::read(wild.text()) == wild);
    CHECK(EqualizerBands::read("99\r\n-99 1.6" + std::string(15 * 2, ' ') + "0 0 0 0 0 0 0 0 0 0 0 0 0 0 0").gains[2] == 2);
    CHECK_THROWS(EqualizerBands::read("1 2 3"), std::runtime_error);
}
static void replaygain() {
    ReplayGain g;
    g.read({{"replaygain_track_gain", "-6.50 dB"}, {"replaygain_track_peak", "0.5"}, {"replaygain_album_gain", "+3,0 dB"}, {"replaygain_album_peak", "junk"}});
    CHECK(g.trackGain == -6.5 && g.trackPeak == 0.5 && g.albumGain == 3 && std::isnan(g.albumPeak));
    ReplayGain opus;
    opus.read({{"r128_track_gain", "-512"}});
    CHECK(opus.trackGain == 3);
    ReplayGainMode m;
    const auto near = [](double a, double b) { return std::abs(a - b) < 1e-12; };
    CHECK(m.scale(g) == 1);
    m.use = ReplayGainMode::Use::Track;
    CHECK(near(m.scale(g), std::pow(10, -6.5 / 20)) && m.scale({}) == 1);
    m.preamp = 20;
    CHECK(m.scale(g) == 2); // held at the peak
    m.preventClipping = false;
    CHECK(near(m.scale(g), std::pow(10, 13.5 / 20)));
    m = {ReplayGainMode::Use::Album};
    CHECK(near(m.scale(g), std::pow(10, 3 / 20.0)));
    CHECK(near(m.scale(opus), std::pow(10, 3 / 20.0))); // no album value: the track's

    // In playback, each track gets its own; one without values stays untouched.
    const Samples a = noise(30000 * 2, 16, 1), b = noise(30000 * 2, 16, 2);
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r));
    p.setReplayGain({ReplayGainMode::Use::Track});
    p.play({{wav("r1.wav", a, 44100, 2, 16), 0, 0, 0, {{"replaygain_track_gain", "-6 dB"}}}, {wav("r2.wav", b, 44100, 2, 16)}});
    p.wait();
    CHECK(p.status().bitPerfect);
    std::lock_guard l(r->mutex);
    CHECK(r->samples.size() == a.size() + b.size() && r->opened.size() == 1);
    for (size_t i = 0; i < a.size(); ++i) CHECK(near(r->samples[i], a[i] * std::pow(10, -0.3)));
    CHECK(std::equal(b.begin(), b.end(), r->samples.begin() + long(a.size())));
}

static void cue() {
    const auto tag = [](const Track& t, const char* name) { for (auto& [k, v] : t.tags) if (k == name) return v; return std::string(); };
    const Samples s = noise(44100 * 2 * 3, 16, 9), s2 = noise(44100 * 2, 16, 10);
    const std::string image = wav("Image.wav", s, 44100, 2, 16), second = wav("second.wav", s2, 44100, 2, 16);
    const std::string text =
        "\xEF\xBB\xBFREM GENRE Pop\r\nREM DATE 1999\r\nREM REPLAYGAIN_ALBUM_GAIN -3.00 dB\r\nPERFORMER \"The Band\"\r\nTITLE \"The Album\"\r\n"
        "FILE \"IMAGE.WAV\" WAVE\r\n  TRACK 01 AUDIO\r\n    TITLE \"One\"\r\n    INDEX 01 00:00:00\r\n"
        "  TRACK 02 AUDIO\r\n    TITLE \"Two\"\r\n    PERFORMER \"Guest\"\r\n    INDEX 00 00:00:60\r\n    INDEX 01 00:01:07\r\n"
        "  TRACK 03 AUDIO\r\n    TITLE \"Three\"\r\n    INDEX 00 00:02:00\r\n"
        "FILE \"second.flac\" WAVE\r\n    INDEX 01 00:00:00\r\n  TRACK 04 MODE1/2352\r\n    INDEX 01 00:00:50\r\n";
    std::ofstream(g_dir + "/album.cue") << text;
    auto t = cueTracks(g_dir + "/album.cue");
    CHECK(t.size() == 3 && t[0].path == image && t[1].path == image && t[2].path == second); // case, and .flac since turned to .wav
    CHECK(t[0].start == 0 && t[0].end == t[1].start && std::abs(t[1].start - (1 + 7 / 75.0)) < 1e-12);
    CHECK(t[1].end == 0 && t[2].end == 50 / 75.0); // to the end of its file; up to the data track
    CHECK(tag(t[0], "title") == "One" && tag(t[0], "artist") == "The Band" && tag(t[1], "artist") == "Guest" && tag(t[1], "album artist") == "The Band");
    CHECK(tag(t[2], "album") == "The Album" && tag(t[2], "tracknumber") == "03" && tag(t[0], "genre") == "Pop" && tag(t[0], "replaygain_album_gain") == "-3.00 dB");

    // Together the tracks are the files, sample for sample; and each can be entered anywhere.
    const size_t cut = (75 + 7) * 588 * 2, last = 50 * 588 * 2;
    auto two = cutToTrack(openNative(t[1]), t[1]);
    CHECK(std::abs(two->info().length - (3 - 82 / 75.0)) < 1e-6);
    CHECK(readAll(*two) == Samples(s.begin() + long(cut), s.end()));
    auto one = cutToTrack(openNative(t[0]), t[0]);
    one->seek(0.25);
    CHECK(readAll(*one) == Samples(s.begin() + 11025 * 2, s.begin() + long(cut)));
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r));
    p.play(t);
    p.wait();
    Samples all = s;
    all.insert(all.end(), s2.begin(), s2.begin() + long(last));
    { std::lock_guard l(r->mutex); CHECK(r->samples == all && r->opened.size() == 1); }

    auto inside = parseCue("FILE \"whatever\" WAVE\nTRACK 1 AUDIO\nINDEX 01 00:00:00\nTRACK 2 AUDIO\nTITLE Caf\xE9 \x80\nINDEX 01 00:01:00", image, true);
    CHECK(inside.size() == 2 && inside[1].path == image && tag(inside[1], "title") == "Caf\u00E9 \u20AC");
    for (const bool big : {false, true}) for (const bool mark : {false, true}) { // as Windows' editor may save them
        std::string wide;
        const std::u16string text = std::u16string(mark ? u"\uFEFF" : u"") + u"TITLE \"\u4E16\u754C\"\r\nTRACK 1 AUDIO\r\nTITLE \"Caf\u00E9 \U0001F3B5\"\r\nINDEX 01 00:00:00\r\n";
        for (const char16_t c : text) { wide += char(big ? c >> 8 : c & 255); wide += char(big ? c & 255 : c >> 8); }
        const auto t = parseCue(wide, image, true);
        CHECK(t.size() == 1 && tag(t[0], "title") == "Caf\u00E9 \U0001F3B5" && tag(t[0], "album") == "\u4E16\u754C");
        for (size_t n = 0; n < wide.size(); ++n) parseCue(wide.substr(0, n), image, true); // cut anywhere
    }
    CHECK(cueTracks(image).empty());
    CHECK_THROWS(cueTracks(g_dir + "/none.cue"), Error);
    for (const char* bad : {"", "TRACK", "INDEX 01 00:00:00", "FILE", "FILE \"", "TRACK 1 AUDIO\nINDEX 01 xx", "TRACK 1 AUDIO\nINDEX 01 00:00:00"}) CHECK(parseCue(bad, image, false).empty());
}

static void resampling() {
    CHECK(closestRate(44100, {44100, 48000}) == 44100 && closestRate(44100, {48000, 88200, 192000}) == 88200);
    CHECK(closestRate(352800, {44100, 176400, 192000}) == 176400 && closestRate(44100, {48000}) == 48000);
    CHECK(closestRate(384000, {44100}) == 44100 && closestRate(22050, {44100, 48000}) == 44100 && closestRate(44100, {}) == 0);

    // Two files joined, one tone: the result must be that tone at the new rate, without a seam.
    constexpr double kPi = 3.14159265358979323846;
    Samples tone(44100 * 2);
    for (size_t i = 0; i < 44100; ++i) { tone[2 * i] = 0.5 * std::sin(2 * kPi * 1000 * double(i) / 44100); tone[2 * i + 1] = -tone[2 * i]; }
    const std::vector<Track> queue{{wav("t1.wav", Samples(tone.begin(), tone.begin() + 30001 * 2), 44100, 2, 32)}, {wav("t2.wav", Samples(tone.begin() + 30001 * 2, tone.end()), 44100, 2, 32)}};
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r, 0, true, 0, 48000));
    p.play(queue);
    p.wait();
    CHECK(!p.status().bitPerfect && p.status().why.rfind("resampled", 0) == 0 && p.status().errors.empty());
    { std::lock_guard l(r->mutex);
        CHECK(r->opened.size() == 1 && std::abs(double(r->samples.size() / 2) - 48000) <= 1);
        for (size_t i = 1000; i < 47000; ++i) {
            const double want = 0.5 * std::sin(2 * kPi * 1000 * double(i) / 48000);
            CHECK(std::abs(r->samples[2 * i] - want) < 1e-6 && std::abs(r->samples[2 * i + 1] + want) < 1e-6);
        }
        r->samples.clear(); }
    p.play(queue, 1); // starts clean, with nothing left from before
    p.wait();
    std::lock_guard l(r->mutex);
    CHECK(std::abs(double(r->samples.size() / 2) - 14099 * 48000 / 44100.0) <= 1);
}

static void resamplerDsp() {
    const auto once = [](const Samples& s, uint32_t from, uint32_t to) { // what a single conversion gives
        Resampler r({from, 2, 3, 0, false}, to);
        Samples out = r.process({{from, 2, 3, 0, false}, s}).samples;
        const Samples rest = r.finish().samples;
        out.insert(out.end(), rest.begin(), rest.end());
        return out;
    };
    const auto settings = [](uint32_t rate, uint32_t times = 0, std::vector<uint32_t> untouched = {}) { ResamplerSettings s; s.rate = rate; s.times = times; s.untouched = std::move(untouched); return s; };
    const Samples a = noise(44100 * 2 * 2, 24, 1), b = noise(48000 * 2, 24, 2);
    const Track low{wav("low.wav", a, 44100, 2, 24)}, high{wav("high.wav", b, 48000, 2, 24)};
    const auto play = [&](const std::vector<Track>& queue, const ResamplerSettings& s, uint32_t only, size_t opened) {
        auto r = std::make_shared<Record>();
        Player p(openNative, std::make_unique<Recorder>(r, 0, true, 0, only), std::make_shared<ResamplerDsp>(s));
        p.play(queue);
        p.wait();
        CHECK(p.status().errors.empty());
        std::lock_guard l(r->mutex);
        if (r->opened.size() != opened) std::printf("opened %zu times, not %zu\n", r->opened.size(), opened);
        CHECK(r->opened.size() == opened);
        return r->samples;
    };
    const auto near = [](const Samples& x, const Samples& y) {
        if (x.size() != y.size()) { std::printf("%zu and %zu samples\n", x.size(), y.size()); return false; }
        double most = 0;
        for (size_t i = 0; i < x.size(); ++i) most = std::max(most, std::abs(x[i] - y[i]));
        if (most > 1e-12) std::printf("differs by %g\n", most);
        return most <= 1e-12;
    };
    CHECK(near(play({low}, settings(96000), 0, 1), once(a, 44100, 96000)));
    // The device has another rate than was chosen: one conversion straight to that, not two; and none if the file has it
    CHECK(near(play({low}, settings(96000), 48000, 1), once(a, 44100, 48000)));
    CHECK(play({high}, settings(96000), 48000, 1) == b);
    CHECK(near(play({low}, settings(0, 2), 48000, 1), once(a, 44100, 48000)));
    // What is left alone is not touched, unless the device has to have something else
    CHECK(play({low}, settings(96000, 0, {44100}), 0, 1) == a && play({high}, settings(48000), 0, 1) == b);
    CHECK(near(play({low}, settings(96000, 0, {44100}), 48000, 1), once(a, 44100, 48000)));
    { // Tracks of one rate still join; one of another rate follows whole
        const Samples c(a.begin(), a.begin() + 50002), d(a.begin() + 50002, a.end());
        CHECK(near(play({{wav("c.wav", c, 44100, 2, 24)}, {wav("d.wav", d, 44100, 2, 24)}}, settings(96000), 0, 1), once(a, 44100, 96000)));
        Samples both = once(a, 44100, 96000);
        const Samples second = once(b, 48000, 96000);
        both.insert(both.end(), second.begin(), second.end());
        CHECK(near(play({low, high}, settings(96000), 0, 1), both));
    }
    { // Changed while it runs: the length stays right
        ResamplerDsp r(settings(96000));
        double seconds = 0;
        for (int i = 0; i < 100; ++i) {
            r.set(i % 3 ? settings(i % 2 ? 48000 : 176400) : settings(44100));
            for (auto& c : r.process({{44100, 2, 3, Samples(8820, 0.1)}}, i == 99 ? uint32_t(bridge::kFlush) : 0).chunks) seconds += double(c.frames()) / c.rate;
        }
        CHECK(std::abs(seconds - 10) < 0.005);
    }
    auto s = settings(192000, 4, {44100, 11025});
    s.phase = Resampler::Phase::Minimum;
    CHECK(ResamplerSettings::from(s.preset()) == s && ResamplerSettings::from({1, 2, 3}) == ResamplerSettings{} && s.wanted(48000) == 192000 && s.wanted(44100) == 44100 && s.wanted(384000) == 384000);
    for (auto phase : {Resampler::Phase::Linear, Resampler::Phase::Intermediate, Resampler::Phase::Minimum}) { // all of them clean
        constexpr double kPi = 3.14159265358979323846;
        Samples tone(44100 * 2);
        for (size_t i = 0; i < 44100; ++i) tone[2 * i] = tone[2 * i + 1] = 0.5 * std::sin(2 * kPi * 1000 * double(i) / 44100);
        Resampler r({44100, 2, 3, 0, false}, 96000, phase);
        const Samples out = r.process({{44100, 2, 3, 0, false}, tone}).samples;
        double sine = 0, cosine = 0, all = 0, left = 0; // the tone itself, everything, and what is not the tone
        const size_t from = 9600, n = 960 * 70;
        const auto phaseAt = [](size_t i) { return 2 * kPi * double(i % 96) / 96; };
        for (size_t i = from; i < from + n; ++i) { sine += out[2 * i] * std::sin(phaseAt(i)) * 2 / double(n); cosine += out[2 * i] * std::cos(phaseAt(i)) * 2 / double(n); }
        for (size_t i = from; i < from + n; ++i) { const double v = out[2 * i], rest = v - sine * std::sin(phaseAt(i)) - cosine * std::cos(phaseAt(i)); all += v * v; left += rest * rest; }
        std::printf("distortion and noise: %.0f dB\n", 10 * std::log10(std::max(left, 1e-30) / all));
        CHECK(left / all < 1e-14);
    }
}

// In pieces of all sizes, as players and other DSPs give them
static Samples through(bridge::Processor& p, const Samples& in, uint32_t rate, uint32_t channels, uint32_t flags = bridge::kEndOfTrack | bridge::kFlush, uint32_t mask = 0, bool delayed = true) {
    Samples out;
    double given = 0;
    size_t size = 1;
    for (size_t at = 0; at < in.size() || !at; at += size * channels) {
        size = size * 7 % 5003 + 1;
        const size_t end = std::min(in.size(), at + size * channels);
        const bool last = end == in.size();
        const auto r = p.process({{rate, channels, mask, Samples(in.begin() + long(at), in.begin() + long(end))}}, last ? flags : 0);
        for (auto& c : r.chunks) { out.insert(out.end(), c.samples.begin(), c.samples.end()); given += double(c.frames()) / c.rate; }
        if (delayed) CHECK(std::abs(given + r.latency - double(end / channels) / rate) < 1e-6); // nothing is lost, and it says how much it holds
        if (last) break;
    }
    return out;
}
static void limiters() {
    const Samples quiet = noise(20000 * 2, 16, 1); // up to full scale
    for (const size_t frames : {size_t(1), size_t(100), size_t(239), size_t(240), size_t(241), size_t(20000)}) {
        const Samples some(quiet.begin(), quiet.begin() + long(frames * 2));
        Limiter l;
        CHECK(through(l, some, 48000, 2) == some); // not a bit of it changes
    }
    { // Two tracks of different rates, and what is held is given out in between
        Limiter l;
        const Samples a = through(l, quiet, 48000, 2, bridge::kEndOfTrack);
        const auto r = l.process({{44100, 2, 0, quiet}}, bridge::kFlush);
        CHECK(a.size() == quiet.size() - 239 * 2 && r.chunks.size() == 3 && r.chunks[0].rate == 48000 && r.chunks[0].frames() == 239 && r.chunks[1].frames() + r.chunks[2].frames() == 20000);
    }
    Samples loud(48000 * 2, 0);
    for (size_t i = 0; i < 48000; ++i) loud[2 * i] = (i / 6000 % 2 ? 2.5 : 0.7) * std::sin(double(i) * 0.05), loud[2 * i + 1] = 0.1;
    loud[2 * 3000] = 7; // on its own
    Limiter l;
    const Samples out = through(l, loud, 48000, 2);
    double most = 0, step = 0, before = 1;
    for (size_t i = 0; i < 48000; ++i) {
        most = std::max(most, std::abs(out[2 * i]));
        const double gain = out[2 * i + 1] / 0.1; // both channels alike
        CHECK(std::abs(out[2 * i] - loud[2 * i] * gain) < 1e-9 && gain <= 1 + 1e-12);
        step = std::max(step, std::abs(gain - before));
        before = gain;
    }
    CHECK(most <= 1 && most > 0.99 && step < 0.005 && out[100] == loud[100]);

    PlainDsp soft(softLimit);
    const Samples bent = through(soft, {0, 0.5, -0.5, 0.75, -3, 100}, 48000, 1);
    CHECK(bent[0] == 0 && bent[1] == 0.5 && bent[2] == -0.5 && bent[3] > 0.7 && bent[3] < 0.75 && bent[4] > -1 && bent[4] < -0.99 && bent[5] <= 1);
}
static void channels() {
    const auto turn = [](PlainDsp::Change change, uint32_t channels, uint32_t mask, Samples in) { PlainDsp p(change); auto r = p.process({{48000, channels, mask, std::move(in)}}); CHECK(r.chunks.size() == 1); return r.chunks[0]; };
    auto c = turn(monoToStereo, 1, 4, {0.25, -1});
    CHECK(c.channels == 2 && c.channelMask == 3 && c.samples == Samples({0.25, 0.25, -1, -1}));
    c = turn(stereoToMono, 2, 3, {0.5, 0.25, 1, 1});
    CHECK(c.channels == 1 && c.channelMask == 4 && c.samples == Samples({0.375, 1}));
    c = turn(stereoToFour, 2, 3, {1, 2});
    CHECK(c.channels == 4 && c.channelMask == 0x33 && c.samples == Samples({1, 2, 1, 2}));
    c = turn(swapStereo, 2, 3, {1, 2, 3, 4});
    CHECK(c.channels == 2 && c.samples == Samples({2, 1, 4, 3}));
    for (auto change : {monoToStereo, stereoToMono, stereoToFour, swapStereo}) { c = turn(change, 6, 0x3F, {1, 2, 3, 4, 5, 6}); CHECK(c.channels == 6 && c.samples == Samples({1, 2, 3, 4, 5, 6})); }
    for (uint32_t few : {1u, 2u}) { c = turn(surroundToStereo, few, 0, {1, 2}); CHECK(c.channels == few && c.samples == Samples({1, 2})); }
    const double all = 1 + 2 * std::sqrt(0.5);
    for (uint32_t mask : {0u, 0x3Fu, 0x60Fu}) { // with speakers at the back or the sides
        const auto one = [&](size_t k) { Samples s(6); s[k] = 1; return turn(surroundToStereo, 6, mask, s).samples; };
        const auto is = [](const Samples& s, double left, double right) { return s.size() == 2 && std::abs(s[0] - left) < 1e-12 && std::abs(s[1] - right) < 1e-12; };
        const double less = std::sqrt(0.5) / all;
        CHECK(is(one(0), 1 / all, 0) && is(one(1), 0, 1 / all) && is(one(2), less, less) && is(one(3), 0, 0) && is(one(4), less, 0) && is(one(5), 0, less));
    }
    for (uint32_t many = 3; many <= 32; ++many) { c = turn(surroundToStereo, many, 0, Samples(many, 1)); CHECK(c.channels == 2 && c.samples[0] > 0.5 && c.samples[0] <= 1 + 1e-12 && std::abs(c.samples[0] - c.samples[1]) < 1e-12); }
}
static void crossfader() {
    CHECK(CrossfaderSettings::from(CrossfaderSettings{700}.preset()) == CrossfaderSettings{700} && CrossfaderSettings::from({}) == CrossfaderSettings{} && CrossfaderSettings::from(CrossfaderSettings{99999}.preset()) == CrossfaderSettings{});
    const Samples a = noise(30000 * 2, 16, 1), b = noise(40000 * 2, 16, 2), tiny = noise(1000 * 2, 16, 3);
    { // Alone, it is the track
        Crossfader x({500});
        CHECK(through(x, a, 10000, 2) == a);
    }
    { // Two of them meet for half a second, and are as they were everywhere else
        Crossfader x({500});
        Samples out = through(x, a, 10000, 2, bridge::kEndOfTrack);
        CHECK(out.size() == a.size() - 5000 * 2);
        const Samples rest = through(x, b, 10000, 2, bridge::kEndOfTrack | bridge::kFlush, 0, false);
        out.insert(out.end(), rest.begin(), rest.end());
        CHECK(out.size() == (30000 + 40000 - 5000) * 2);
        CHECK(std::equal(a.begin(), a.begin() + 25000 * 2, out.begin()) && std::equal(b.begin() + 5000 * 2, b.end(), out.begin() + 30000 * 2));
        for (size_t i = 0; i < 5000; ++i) {
            const double at = (double(i) + 0.5) / 5000 * std::acos(0.0);
            CHECK(std::abs(out[(25000 + i) * 2] - (a[(25000 + i) * 2] * std::cos(at) + b[i * 2] * std::sin(at))) < 1e-9);
        }
    }
    { // One too short for it overlaps by half of its length; another rate not at all
        Crossfader x({500});
        size_t frames = 0;
        for (auto* s : {&a, &tiny, &b}) frames += through(x, *s, 10000, 2, bridge::kEndOfTrack, 0, false).size() / 2;
        const auto r = x.process({{20000, 2, 0, a}}, bridge::kFlush);
        CHECK(r.chunks.size() >= 2 && r.chunks[0].rate == 10000);
        for (auto& c : r.chunks) if (c.rate == 10000) frames += c.frames();
        CHECK(frames == 30000 + 1000 + 40000 - 5000 - 500);
        size_t other = 0;
        for (auto& c : r.chunks) if (c.rate == 20000) other += c.frames();
        CHECK(other == 30000);
    }
    { // Changed while it runs, also to nothing
        Crossfader x({500});
        size_t frames = 0;
        for (uint32_t length : {500, 100, 900, 0, 300}) { x.set({length}); frames += through(x, a, 10000, 2, 0, 0, false).size() / 2; }
        for (auto& c : x.process({}, bridge::kFlush).chunks) frames += c.frames();
        CHECK(frames == 5 * 30000);
    }
    for (const bool later : {false, true}) { // In the player, whether or not it knows what comes next. The track changes as the next one is heard
        auto r = std::make_shared<Record>();
        const std::vector<Track> queue{{wav("fade1.wav", a, 44100, 2, 16), 0}, {wav("fade2.wav", b, 44100, 2, 16), 0}};
        Player p(openNative, std::make_unique<Recorder>(r, 1), std::make_shared<Crossfader>(CrossfaderSettings{200}));
        if (later) p.play({queue[0]}, 0, 0, true); else p.play(queue);
        double last = 0;
        bool given = !later;
        while (p.status().state != Player::State::Stopped) {
            const auto s = p.status();
            if (!given && s.waiting) { given = p.setNext(queue[1]); CHECK(!p.status().waiting); }
            else if (later && given && s.waiting) p.setNext(std::nullopt);
            if (s.track == 0) last = std::max(last, s.position);
            std::this_thread::sleep_for(1ms);
        }
        p.wait();
        std::lock_guard l(r->mutex);
        CHECK(r->samples.size() == (30000 + 40000 - 8820) * 2 && r->opened.size() == 1);
        CHECK(last > 0.4 && last < 30000 / 44100.0 + 0.01);
    }
}
static void silence() {
    CHECK(SkipSilenceSettings::from(SkipSilenceSettings{700, -50}.preset()) == (SkipSilenceSettings{700, -50}) && SkipSilenceSettings::from({1}) == SkipSilenceSettings{});
    const auto piece = [](size_t frames, double v) { return Samples(frames * 2, v); };
    const auto all = [](std::initializer_list<Samples> parts) { Samples s; for (auto& p : parts) s.insert(s.end(), p.begin(), p.end()); return s; };
    SkipSilence s({500, -60});
    CHECK(through(s, all({piece(3000, 0), piece(100, 0.5), piece(400, 0.0005), piece(100, -0.5), piece(9000, 0.0009), piece(100, 0.002), piece(2000, 0)}), 1000, 2, bridge::kFlush, 0, false)
          == all({piece(500, 0), piece(100, 0.5), piece(400, 0.0005), piece(100, -0.5), piece(500, 0.0009), piece(100, 0.002), piece(500, 0)}));
    CHECK(through(s, piece(1000, 0), 1000, 2, 0, 0, false).empty()); // it goes on from one track to the next
    s.reset();
    Samples one = piece(1000, 0);
    for (size_t i = 0; i < 1000; ++i) one[2 * i + 1] = 0.1; // only one side
    CHECK(through(s, one, 1000, 2, 0, 0, false) == one);
}

// One from native/, among the files that FFmpeg plays: gaplessly, with all of its samples, and from anywhere
static void nativeDecoder() {
    const Track file{g_dir + "/own.TMPL"};
    const Samples a = noise(30000 * 2, 16, 1), b = noise(20000 * 2, 16, 2);
    std::ofstream out(file.path, std::ios::binary);
    const auto number = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) out.put(char(v >> (8 * i))); };
    out << "TMPL";
    number(44100, 4);
    number(2, 4);
    for (double s : a) number(uint32_t(int32_t(std::lround(s * 32768))), 2);
    out.close();
    CHECK_THROWS(openNative(file), std::exception); // FFmpeg does not know it
    auto plugin = lv::native::decoder_template();
    lv::native::addDecoder(plugin);
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r));
    p.play({file, {wav("after.wav", b, 44100, 2, 16)}});
    p.wait();
    Samples all = a;
    all.insert(all.end(), b.begin(), b.end());
    std::lock_guard l(r->mutex);
    CHECK(r->samples == all && r->opened.size() == 1 && p.status().errors.empty());
}

static void sinkNames() {
    const std::string a = "alsa_output.pci-0000_10_00.4.analog-stereo", b = "alsa_output.usb-Some_DAC-00.pro-output-0";
    CHECK(withoutNumber(a) == a && withoutNumber(a + ".4") == a && withoutNumber(a + ".99") == a && withoutNumber("pipewire:" + b + ".12") == "pipewire:" + b);
    for (const std::string same : {"alsa_output.x.1", "alsa_output.x.0", "alsa_output.x.04", "alsa_output.x.100", "alsa_output.x.", "alsa_output.x.4a", "bluez_output.AA_BB.2", "hw:CARD=A,DEV=0", "pipewire", ""}) CHECK(withoutNumber(same) == same);
    CHECK(matchingSink(a + ".4", {b, a}) == a && matchingSink(a, {b, a + ".7"}) == a + ".7" && matchingSink(a + ".4", {a + ".5", b}) == a + ".5");
    CHECK(matchingSink(a, {a + ".2", a}) == a && matchingSink(a + ".2", {a, a + ".2"}) == a + ".2"); // two of a kind
    CHECK(matchingSink(a + ".3", {a, a + ".2"}).empty() && matchingSink(a, {b}).empty() && matchingSink(a, {}).empty());
}
static void usb() {
    const std::string text = "Some DAC at usb, high speed : USB Audio\n\nPlayback:\n  Status: Stop\n"
        "  Interface 1\n    Altset 1\n    Format: S32_LE\n    Channels: 2\n    Rates: 44100, 48000, 192000\n    Bits: 24\n    Channel map: FL FR\n"
        "  Interface 1\n    Altset 2\n    Format: S16_LE\n    Channels: 2\n    Rates: 44100, 48000\n    Bits: 16\n\n"
        "Capture:\n  Interface 2\n    Altset 1\n    Format: S32_LE\n    Channels: 4\n    Rates: 8000 - 96000 (continuous)\n    Bits: 20\n";
    const auto bits = [&](const char* format, uint32_t channels, uint32_t rate) { std::istringstream in(text); return usbBits(in, format, channels, rate); };
    CHECK(bits("S32_LE", 2, 44100) == 24 && bits("S16_LE", 2, 48000) == 16);
    CHECK(bits("S32_LE", 4, 48000) == 0 && bits("S32_LE", 2, 96000) == 0 && bits("S24_3LE", 2, 44100) == 0); // capture only; not offered
}

static void next(bool withDsps) { // tracks given one at a time still join
    std::vector<Track> tracks;
    Samples all;
    for (unsigned i = 0; i < 7; ++i) {
        const Samples s = noise((i % 3 == 1 ? 500 : 40000) * 2, 16, i);
        tracks.push_back({wav("next" + std::to_string(i) + ".wav", s, 44100, 2, 16), 0});
        if (i != 2) all.insert(all.end(), s.begin(), s.end());
    }
    const Track missing{g_dir + "/none.wav"};
    std::vector<Track> order{tracks[0], tracks[1], missing, tracks[3], tracks[4], tracks[5], tracks[6]};
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r, 5), withDsps ? std::make_shared<Amplifier>() : nullptr);
    CHECK(!p.setNext(tracks[1]));
    p.play({order[0]}, 0, 0, true);
    CHECK(p.setNext(tracks[2]) && p.setNext(std::nullopt) && p.setNext(order[1])); // the last word counts
    size_t given = 1;
    for (int i = 0; i < 3000 && p.status().state != Player::State::Stopped; ++i) {
        const auto s = p.status();
        if ((s.waiting ? s.decoding : s.track) == given && p.setNext(given + 1 < order.size() ? std::optional(order[given + 1]) : std::nullopt)) ++given;
        std::this_thread::sleep_for(2ms);
    }
    p.wait();
    CHECK(p.status().errors.size() == 1 && given == order.size());
    CHECK(!p.setNext(tracks[1]));
    std::lock_guard l(r->mutex);
    CHECK(r->samples == all && r->opened.size() == 1 && r->drains == 1);
}

static void volume() { // reaches what is already queued for a sound server
    struct Server : RingOutput {
        Server() { allocate({1000, 2, 3, 0, false}); }
        Format open(const Format& f) override { return f; }
        std::vector<Condition> conditions(const Format&) const override { return {{"Nothing in between", false, "in between"}}; }
        std::string description() const override { return ""; }
        double deviceDelay() override { return 0; }
        std::string failure() override { return ""; }
        std::vector<float> fetch(size_t n) { std::vector<float> v; take(n, [&](size_t, const float* f) { v.insert(v.end(), f, f + 2); }); return v; }
    } o;
    // Writing waits when the queue is full, and so starts playback
    std::thread writer([&] { o.write({{1000, 2, 3, 0, false}, std::vector<double>(600 * 2, 0.5)}); });
    std::vector<float> got;
    eventually([&] { got = o.fetch(10); return !got.empty(); });
    CHECK(got == std::vector<float>(20, 0.5f));
    CHECK(o.setGain(0.5));
    got = o.fetch(10);
    CHECK(got.size() == 20 && got[0] > 0.47f && got[0] == got[1] && got[18] == 0.25f && std::is_sorted(got.rbegin(), got.rend()));
    CHECK(o.fetch(10) == std::vector<float>(20, 0.25f));
    o.setGain(1);
    o.fetch(10);
    CHECK(o.fetch(10) == std::vector<float>(20, 0.5f));
    while (o.delay() > 0.2) { o.fetch(50); std::this_thread::sleep_for(5ms); }
    writer.join();
}

// A sound server that listens. Its device plays 10 ms at a time
class Ear : public RingOutput {
    std::thread thread_;
    std::atomic<bool> quit_{false};
    std::mutex mutex_;
    std::vector<float> heard_; // the first channel, with silence while nothing plays

public:
    ~Ear() override { end(); }
    void end() { quit_ = true; if (thread_.joinable()) thread_.join(); }
    Format open(const Format& f) override {
        end();
        quit_ = false;
        allocate(f);
        thread_ = std::thread([this] {
            auto next = std::chrono::steady_clock::now();
            while (!quit_) {
                std::vector<float> v(format_.rate / 100);
                take(v.size(), [&](size_t i, const float* f) { v[i] = f[0]; });
                { std::lock_guard l(mutex_); heard_.insert(heard_.end(), v.begin(), v.end()); }
                std::this_thread::sleep_until(next += 10ms);
            }
        });
        return f;
    }
    std::vector<float> heard() { std::lock_guard l(mutex_); return heard_; }
    std::vector<Condition> conditions(const Format&) const override { return {}; }
    std::string description() const override { return "ear"; }
    double deviceDelay() override { return 0; }
    std::string failure() override { return ""; }
};
static void fading() {
    const uint32_t rate = 48000;
    const auto level = [&](const char* name, double v, double seconds = 20) { return Track{wav(name, Samples(size_t(rate * seconds) * 2, v), rate, 2, 16), 0}; };
    const Track one = level("level1.wav", 0.5), two = level("level2.wav", -0.25);
    const auto step = [](const std::vector<float>& v) { float most = 0; for (size_t i = 1; i < v.size(); ++i) most = std::max(most, std::abs(v[i] - v[i - 1])); return most; };
    const auto steepest = 0.5f / (0.1f * rate) * 1.05f; // of a fade of 100 ms
    for (const bool processed : {false, true}) {
        auto own = std::make_unique<Ear>();
        Ear& ear = *own;
        Player p(openNative, std::move(own), processed ? std::make_shared<Amplifier>() : nullptr);
        Player::Fades f;
        f.pause = f.seek = f.manual = {0.1, 0.1};
        p.setFades(f);
        const auto now = [&] { const auto v = ear.heard(); return v.empty() ? 0.f : v.back(); };
        const auto since = [&](size_t from) { const auto v = ear.heard(); return std::vector<float>(v.begin() + long(std::min(from, v.size())), v.end()); };
        p.play({one, two});
        eventually([&] { return now() == 0.5f; });
        CHECK(p.status().bitPerfect != processed);
        std::this_thread::sleep_for(300ms); // more than the device holds, so that it is full
        for (int i = 0; i < 2; ++i) { // Paused and resumed. It is heard soon, though the device holds 0.4 s
            size_t from = ear.heard().size();
            const double at = p.status().position;
            p.pause(true);
            CHECK(p.status().state == Player::State::Paused);
            std::this_thread::sleep_for(250ms);
            CHECK(now() == 0 && step(since(from)) <= steepest && std::abs(p.status().position - at - 0.1) < 0.09);
            from = ear.heard().size();
            p.pause(false);
            std::this_thread::sleep_for(250ms);
            CHECK(now() == 0.5f && step(since(from)) <= steepest);
        }
        { // Changed one's mind halfway
            const size_t from = ear.heard().size();
            p.pause(true);
            std::this_thread::sleep_for(50ms);
            p.pause(false);
            std::this_thread::sleep_for(250ms);
            const auto v = since(from);
            CHECK(now() == 0.5f && step(v) <= steepest && *std::min_element(v.begin(), v.end()) > 0.05f);
        }
        size_t from = ear.heard().size();
        p.seek(10);
        CHECK(std::abs(p.status().position - 10) < 0.01);
        p.seek(11);
        p.seek(12); // in quick succession: still one fade
        eventually([&] { const auto v = since(from); return now() == 0.5f && std::count(v.begin(), v.end(), 0.f) > 0; });
        CHECK(step(since(from)) <= steepest && p.status().position >= 12 && p.status().position < 12.6);
        from = ear.heard().size();
        p.skipTo(1);
        eventually([&] { return now() == -0.25f; });
        CHECK(step(since(from)) <= steepest);
        p.pause(true);
        std::this_thread::sleep_for(250ms);
        from = ear.heard().size();
        p.seek(3); // while paused, nothing is heard until it goes on
        std::this_thread::sleep_for(100ms);
        for (float v : since(from)) CHECK(v == 0);
        p.pause(false);
        eventually([&] { return now() == -0.25f; });
        CHECK(step(since(from)) <= steepest);
        std::this_thread::sleep_for(300ms);
        from = ear.heard().size();
        p.stop();
        CHECK(p.status().state == Player::State::Stopped);
        std::this_thread::sleep_for(250ms);
        CHECK(now() == 0 && step(since(from)) <= steepest);
        // Without fades it ends at once
        p.setFades({});
        p.play({one});
        eventually([&] { return now() == 0.5f; });
        from = ear.heard().size() - 1; // with the last of the tone, even if no more of it is heard
        p.stop();
        std::this_thread::sleep_for(60ms);
        CHECK(step(since(from)) == 0.5f && now() == 0);
    }
    // Between tracks that follow by themselves, and only there
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r));
    Player::Fades f;
    f.automatic = {0.1, 0.2};
    p.setFades(f);
    p.play({level("short1.wav", 0.5, 1), level("short2.wav", 0.5, 1)});
    p.wait();
    std::lock_guard l(r->mutex);
    const auto at = [&](double seconds) { return r->samples[size_t(seconds * rate) * 2]; };
    CHECK(r->samples.size() == rate * 4 && at(0) == 0.5 && at(0.79) == 0.5 && std::abs(at(0.9) - 0.25) < 0.001 && at(1) < 0.001 && std::abs(at(1.05) - 0.25) < 0.001 && at(1.11) == 0.5 && std::abs(at(1.9) - 0.25) < 0.001);
}

static void ogg() {
    const auto number = [](size_t n) { std::string s; for (int i = 0; i < 4; ++i) s += char(n >> 8 * i); return s; };
    const auto comment = [&](std::vector<std::string> fields) {
        std::string s = number(3) + "enc" + number(fields.size());
        for (auto& f : fields) s += number(f.size()) + f;
        return s;
    };
    const auto pages = [](const std::vector<std::string>& packets) { // each page holds up to 100 segments
        std::string lacing, body, out;
        bool first = true;
        const auto flush = [&] {
            out += std::string("OggS\0", 5) + char(first ? 2 : 0) + std::string(20, '\7') + char(lacing.size()) + lacing + body;
            lacing.clear(); body.clear(); first = false;
        };
        for (auto& p : packets) {
            for (size_t at = 0;; at += 255) {
                const size_t n = std::min<size_t>(255, p.size() - at);
                lacing += char(n);
                body += p.substr(at, n);
                if (lacing.size() == 100) flush();
                if (n < 255) break;
            }
            if (first) flush();
        }
        if (!lacing.empty()) flush();
        return out;
    };
    const std::string all = "joined in the middle OggOggSO" + pages({"OpusHead", "OpusTags" + comment({"TITLE=One", "pic=" + std::string(100000, 'x'), "Artist=A=B"}), "audio"})
        + pages({"\x7F" "FLAC", std::string("\4\0\0\0", 4) + comment({"title=Two"}), "\xFF" "audio"}) + pages({"\1vorbis", "\3vorbis" + comment({}), "\5vorbis"})
        + pages({"\1vorbis", "\3vorbis" + number(1u << 31), "x"});
    for (const size_t piece : {size_t(1), size_t(13), size_t(4096), all.size()}) {
        OggSongs reader;
        std::vector<Fields> songs;
        for (size_t at = 0; at < all.size(); at += piece) {
            const std::string part = all.substr(at, piece); // copied, for the address sanitizer
            for (auto& s : reader.add(reinterpret_cast<const uint8_t*>(part.data()), part.size())) songs.push_back(s);
        }
        CHECK(songs.size() == 4 && songs[0].size() == 3 && songs[0][0] == (Fields::value_type{"title", "One"}) && songs[0][2] == (Fields::value_type{"artist", "A=B"}));
        CHECK(songs[1] == (Fields{{"title", "Two"}}) && songs[2].empty() && songs[3].empty());
    }
}

// A file with two sounds, of which one is chosen
static void streams() {
    // What is said about one that is alone
    CHECK(describe("FLAC", "", 851.4, 44100, 2) == "FLAC, 851 kbps, 44100Hz, 2ch" && describe("", "", 0, 0, 6) == "6ch" && codecName("pcm_s16le") == "PCM" && codecName("mp3") == "MP3");
    for (const char* mark : {"Xing", "Info", ""}) { // silent frames of 128 kbps
        const std::string file = "alone-test.mp3";
        {
            std::ofstream out(file, std::ios::binary);
            out.write("ID3\4\0\0\0\0\0\4\0\0\0\0", 14);
            for (int n = 0; n < 60; ++n) {
                std::string frame(417, '\0');
                frame.replace(0, 3, "\xFF\xFB\x90");
                if (!n) frame.replace(36, std::strlen(mark), mark);
                out << frame;
            }
        }
        const auto s = openNative({file});
        CHECK(s->info().stream == 0 && s->info().streams == std::vector<std::string>{std::string("MP3 / ") + (*mark == 'X' ? "VBR" : "CBR") + ", 128 kbps, 44100Hz, 2ch"});
        std::remove(file.c_str());
    }
    const std::string path = "streams-test.mka";
    AVFormatContext* f = nullptr;
    CHECK(avformat_alloc_output_context2(&f, nullptr, "matroska", path.c_str()) >= 0);
    for (int n = 0; n < 2; ++n) {
        AVStream* s = avformat_new_stream(f, nullptr);
        s->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
        s->codecpar->codec_id = AV_CODEC_ID_PCM_S16LE;
        s->codecpar->format = AV_SAMPLE_FMT_S16;
        s->codecpar->sample_rate = 8000;
        s->codecpar->bits_per_coded_sample = 16;
        av_channel_layout_default(&s->codecpar->ch_layout, 1);
        s->time_base = {1, 8000};
        av_dict_set(&s->metadata, "language", n ? "deu" : "eng", 0);
        if (n) av_dict_set(&s->metadata, "title", "Commentary", 0);
    }
    CHECK(avio_open(&f->pb, path.c_str(), AVIO_FLAG_WRITE) >= 0 && avformat_write_header(f, nullptr) >= 0);
    for (int part = 0; part < 10; ++part)
        for (int n = 0; n < 2; ++n) {
            AVPacket* p = av_packet_alloc();
            CHECK(av_new_packet(p, 1600) >= 0);
            for (int i = 0; i < 800; ++i) { p->data[2 * i] = 0; p->data[2 * i + 1] = n ? 0x20 : 0x40; } // 0.25 and 0.5
            p->stream_index = n;
            p->pts = p->dts = av_rescale_q(part * 800, {1, 8000}, f->streams[n]->time_base);
            p->duration = av_rescale_q(800, {1, 8000}, f->streams[n]->time_base);
            CHECK(av_interleaved_write_frame(f, p) >= 0);
            av_packet_free(&p);
        }
    CHECK(av_write_trailer(f) >= 0);
    avio_closep(&f->pb);
    avformat_free_context(f);
    for (int wanted : {-1, 0, 1, 7}) {
        Track t{path};
        t.stream = wanted;
        const auto s = openNative(t);
        CHECK(s->info().streams == (std::vector<std::string>{"1: eng, PCM, 128 kbps, 8000Hz, 1ch", "2: Commentary, deu, PCM, 128 kbps, 8000Hz, 1ch"}));
        const int is = wanted == 1 ? 1 : 0; // the usual one if there is none like that
        CHECK(s->info().stream == is);
        for (const double at : {0.0, 0.5}) {
            if (at > 0) s->seek(at);
            Block b;
            size_t frames = 0;
            while (s->read(b)) { frames += b.frames(); for (double v : b.samples) CHECK(v == (is ? 0.25 : 0.5)); }
            CHECK(frames == size_t((1 - at) * 8000));
        }
    }
    std::remove(path.c_str());
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    char dir[] = "/tmp/luvar-audio-XXXXXX";
    CHECK(mkdtemp(dir));
    g_dir = dir;
    const std::string t = argv[1];
    if (t == "samples") samples();
    else if (t == "files") files();
    else if (t == "gapless") gapless();
    else if (t == "controls") controls();
    else if (t == "ahead") ahead();
    else if (t == "dsps") dsps();
    else if (t == "changing-dsps") changingDsps();
    else if (t == "formats") formats();
    else if (t == "dynamics") dynamics();
    else if (t == "errors") errors();
    else if (t == "broken-outputs") brokenOutputs();
    else if (t == "gain") gain();
    else if (t == "replaygain") replaygain();
    else if (t == "loudness") loudness();
    else if (t == "equalizer") equalizer();
    else if (t == "resampler-dsp") resamplerDsp();
    else if (t == "limiters") limiters();
    else if (t == "channels") channels();
    else if (t == "crossfader") crossfader();
    else if (t == "silence") silence();
    else if (t == "fading") fading();
    else if (t == "native-decoder") nativeDecoder();
    else if (t == "dsd") dsd();
    else if (t == "cue") cue();
    else if (t == "resampling") resampling();
    else if (t == "usb") usb();
    else if (t == "sink-names") sinkNames();
    else if (t == "next") { next(false); next(true); }
    else if (t == "volume") volume();
    else if (t == "ogg") ogg();
    else if (t == "streams") streams();
    else return 2;
    std::filesystem::remove_all(g_dir);
}
