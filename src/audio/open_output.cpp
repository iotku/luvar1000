#include "output.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace lv::audio {

#ifdef HAVE_PIPEWIRE
std::unique_ptr<Output> openPipewire(const std::string& target, int buffer, bool exclusive);
std::vector<Device> listPipewireDevices(); // card is a number
bool pipewireRuns();
#else
static std::unique_ptr<Output> openPipewire(const std::string&, int, bool) { throw Error("built without PipeWire"); }
static std::vector<Device> listPipewireDevices() { return {}; }
static bool pipewireRuns() { return false; }
#endif
#ifdef HAVE_JACK
std::unique_ptr<Output> openJack();
#else
static std::unique_ptr<Output> openJack() { throw Error("built without JACK"); }
#endif
std::unique_ptr<Output> openAlsa(const std::string& device, uint32_t bits, bool dopOnly);
std::vector<Device> listAlsaDevices();
std::string alsaCard(int number);

namespace {
// Takes audio at the speed a device would.
class NullOutput : public Output {
    using Clock = std::chrono::steady_clock;
    Clock::time_point end_{}; // when all that was written would have been heard
    Format format_;

public:
    Format open(const Format& f) override { return format_ = f; }
    void write(const Block& b) override {
        end_ = std::max(end_, Clock::now()) + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(b.seconds()));
        if (delay() > 0.1) std::this_thread::sleep_for(std::chrono::duration<double>(delay() - 0.1));
    }
    void drain() override { std::this_thread::sleep_until(end_); }
    void drop() override { end_ = {}; }
    bool pause(bool) override { return false; }
    double delay() override { return std::max(0.0, std::chrono::duration<double>(end_ - Clock::now()).count()); }
    std::vector<Condition> conditions(const Format&) const override { return {}; }
    std::string brief() const override { return "silence"; }
    uint32_t deviceRate() const override { return format_.rate; }
    std::string description() const override { return "silence, " + rateName(format_.rate); }
};
// One that could not even be made.
class BrokenOutput : public Output {
    const std::string why_;

public:
    explicit BrokenOutput(std::string why) : why_(std::move(why)) {}
    Format open(const Format&) override { throw Error(why_); }
    void write(const Block&) override {}
    void drain() override {}
    void drop() override {}
    bool pause(bool) override { return true; }
    double delay() override { return 0; }
    std::vector<Condition> conditions(const Format&) const override { return {}; }
    std::string description() const override { return "nothing"; }
};
} // namespace

std::unique_ptr<Output> brokenOutput(const std::string& why) { return std::make_unique<BrokenOutput>(why); }

std::unique_ptr<Output> openOutput(const std::string& device, int buffer, bool exclusive, uint32_t bits, bool dopOnly) {
    if (device.empty()) return pipewireRuns() ? openPipewire("", buffer, exclusive) : openAlsa("default", bits, dopOnly);
    if (device == "null") return std::make_unique<NullOutput>();
    if (device == "jack") return openJack();
    if (device == "pipewire") return openPipewire("", buffer, exclusive);
    if (device.rfind("pipewire:", 0) == 0) return openPipewire(device.substr(9), buffer, exclusive);
    return openAlsa(device, bits, dopOnly);
}

std::string withoutNumber(const std::string& sink) {
    if (sink.find("alsa_output.") != (sink.rfind("pipewire:", 0) == 0 ? 9 : 0)) return sink; // others end in numbers that mean something
    const size_t dot = sink.rfind('.'), digits = sink.size() - dot - 1; // 2 to 99
    if (digits < 1 || digits > 2 || sink.find_first_not_of("0123456789", dot + 1) != sink.npos || sink[dot + 1] == '0' || sink.substr(dot) == ".1") return sink;
    return sink.substr(0, dot);
}
std::string matchingSink(const std::string& name, const std::vector<std::string>& there) {
    std::string found;
    int count = 0; // two cards of the same kind can only be told apart by the number
    for (auto& s : there) {
        if (s == name) return s;
        if (withoutNumber(s) == withoutNumber(name)) { found = s; ++count; }
    }
    return count == 1 ? found : "";
}

bool hasPipewire() {
#ifdef HAVE_PIPEWIRE
    return true;
#else
    return false;
#endif
}
bool hasJack() {
#ifdef HAVE_JACK
    return true;
#else
    return false;
#endif
}
std::vector<Device> listDevices() {
    auto all = listAlsaDevices();
    for (auto& d : listPipewireDevices()) {
        if (!d.card.empty()) d.card = alsaCard(std::atoi(d.card.c_str()));
        all.push_back(d);
    }
    return all;
}

} // namespace lv::audio
