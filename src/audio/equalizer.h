// An 18-band graphic equalizer, half an octave a band.
#pragma once
#include "bridge/worker_client.h"

#include <array>
#include <mutex>
#include <string>

namespace lv::audio {

struct EqualizerBands {
    static constexpr size_t kCount = 18;
    static constexpr double kFrequencies[kCount] = {55, 77, 110, 156, 220, 311, 440, 622, 880, 1200, 1800, 2500, 3500, 5000, 7000, 10000, 14000, 20000};
    static constexpr int kMost = 20; // dB, up and down
    std::array<int, kCount> gains{}; // dB

    bool flat() const { return *this == EqualizerBands{}; }
    bool operator==(const EqualizerBands&) const = default;
    bridge::Bytes preset() const;
    static EqualizerBands from(const bridge::Bytes& preset); // flat if it makes no sense
    // As files hold them: a number per line. Throws std::runtime_error
    std::string text() const;
    static EqualizerBands read(const std::string& text);
};

// Without delay, and without touching the audio while it is flat.
class Equalizer : public bridge::Processor {
public:
    explicit Equalizer(const EqualizerBands& bands = {}) : wanted_(bands) {}
    void set(const EqualizerBands& bands) { std::lock_guard lock(mutex_); wanted_ = bands; } // from any thread, while it runs
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t flags = 0) override;
    void reset() override;

private:
    struct Filter { double b0, b1, b2, a1, a2; };
    struct Memory { double one = 0, two = 0; };
    struct Setting { EqualizerBands bands; std::vector<Filter> filters; std::vector<Memory> memory; }; // memory: channels of each filter
    static std::vector<Filter> design(const EqualizerBands& bands, double rate);
    static void run(Setting& setting, std::vector<double>& samples, uint32_t channels);

    std::mutex mutex_;
    EqualizerBands wanted_;
    Setting now_; // of the thread that calls process()
    uint32_t rate_ = 0, channels_ = 0;
    bool begun_ = false; // something was heard with it, so changes must be smooth
};

} // namespace lv::audio
