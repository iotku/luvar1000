#include "audio/player.h"
#include "check.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>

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
    uint32_t refused_, rate_ = 0;

public:
    Recorder(std::shared_ptr<Record> r, double speed = 0, bool canPause = true, uint32_t refused = 0)
        : r_(std::move(r)), speed_(speed), canPause_(canPause), refused_(refused) {}
    void open(const Format& f) override {
        if (f.rate == refused_) throw Error("rate refused");
        std::lock_guard l(r_->mutex);
        r_->opened.push_back(f);
        rate_ = f.rate;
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
    bool exact(const Format& f) const override { return f.bits != 0; }
    std::string description() const override { return "recorder"; }
};

template <class F> static void eventually(F f) {
    for (int i = 0; i < 1000; ++i) { if (f()) return; std::this_thread::sleep_for(10ms); }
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

static void controls() {
    const Samples a = noise(44100 * 2 * 3, 16, 1), b = noise(44100 * 2, 16, 2);
    const std::vector<Track> queue{{wav("a.wav", a, 44100, 2, 16), 0}, {wav("b.wav", b, 44100, 2, 16), 0}};
    for (bool canPause : {true, false}) {
        auto r = std::make_shared<Record>();
        const auto written = [&] { std::lock_guard l(r->mutex); return r->samples.size(); };
        Player p(openNative, std::make_unique<Recorder>(r, 2, canPause));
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

static void gain() {
    const Samples a = noise(5000 * 2, 16, 1);
    auto r = std::make_shared<Record>();
    Player p(openNative, std::make_unique<Recorder>(r));
    p.setGain(-6);
    p.play({{wav("g.wav", a, 44100, 2, 16), 0}});
    p.wait();
    CHECK(!p.status().bitPerfect && !p.status().why.empty());
    std::lock_guard l(r->mutex);
    CHECK(r->samples.size() == a.size());
    for (size_t i = 0; i < a.size(); ++i) CHECK(std::abs(r->samples[i] - a[i] * std::pow(10, -0.3)) < 1e-12);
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
    else if (t == "formats") formats();
    else if (t == "errors") errors();
    else if (t == "gain") gain();
    else return 2;
    std::filesystem::remove_all(g_dir);
}
