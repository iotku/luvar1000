// Small DSPs that are always there: limiters, channel conversions, a crossfader, and one that skips silence.
// All of them leave audio that is not their concern exactly as it is.
#pragma once
#include "bridge/worker_client.h"
#include "source.h"

#include <deque>
#include <functional>
#include <mutex>

namespace lv::audio {

// One that turns each piece into another, without memory of what came before.
class PlainDsp : public bridge::Processor {
public:
    using Change = void (*)(bridge::Chunk&);
    explicit PlainDsp(Change change) : change_(change) {}
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t = 0) override {
        bridge::ProcessResult r{0, in};
        for (auto& c : r.chunks) if (c.channels) change_(c);
        return r;
    }
    void reset() override {}

private:
    const Change change_;
};
void monoToStereo(bridge::Chunk& c);
void stereoToMono(bridge::Chunk& c);
void stereoToFour(bridge::Chunk& c);
void surroundToStereo(bridge::Chunk& c); // any number of channels above two; no louder than full scale
void swapStereo(bridge::Chunk& c);
void softLimit(bridge::Chunk& c);        // bends what is above -6 dB so that it stays below 0 dB

// Turns the volume down shortly before a peak above 0 dB, and up again after it.
class Limiter : public bridge::Processor {
public:
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t flags = 0) override;
    void reset() override;

private:
    void start(const Format& format);
    void push(const double* frame, std::vector<double>& out); // null: silence, to get the last frames out
    void finish(std::vector<bridge::Chunk>& out);

    Format format_; // rate 0 before the first
    size_t window_ = 0, count_ = 0, reduced_ = 0; // frames looked ahead; frames so far; how many of gains_ are below 1
    std::vector<double> late_, gains_; // rings of window_ frames
    std::deque<std::pair<size_t, double>> least_; // frame and gain it needs, rising: the first is the least in the window
    double gain_ = 1, sum_ = 0, back_ = 0;
};

struct CrossfaderSettings {
    static constexpr uint32_t kMost = 30000;
    uint32_t length = 5000; // ms
    bool operator==(const CrossfaderSettings&) const = default;
    bridge::Bytes preset() const;
    static CrossfaderSettings from(const bridge::Bytes& preset);
};
// The end of a track fades out while the next one fades in. Tracks shorter than twice the length get a shorter one.
// Holds back that much audio. Tracks that differ in rate or channels follow each other as they are.
class Crossfader : public bridge::Processor {
public:
    explicit Crossfader(const CrossfaderSettings& settings = {}) : settings_(settings) {}
    void set(const CrossfaderSettings& settings) { std::lock_guard lock(mutex_); settings_ = settings; }
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t flags = 0) override;
    void reset() override;

private:
    size_t held() const { return format_.channels ? held_.size() / format_.channels - front_ : 0; }
    size_t length() const; // in frames
    void take(size_t frames, std::vector<bridge::Chunk>& out);
    void overlap();

    mutable std::mutex mutex_;
    CrossfaderSettings settings_;
    // Of the thread that calls process(); positions are frames in held_
    Format format_;
    std::vector<double> held_;
    size_t front_ = 0, at_ = 0;       // what was not given out yet begins; the next frame belongs
    size_t track_ = 0;                // frames that the current one has had
    size_t faded_ = 0, fade_ = 0;     // how far the fading in is, and of how much
    bool ended_ = false;              // a track; whether another follows is not known yet
};

struct SkipSilenceSettings {
    uint32_t length = 1000; // ms that are left of a longer silence
    int32_t level = -60;    // dB, at or below which it is silent
    bool operator==(const SkipSilenceSettings&) const = default;
    bridge::Bytes preset() const;
    static SkipSilenceSettings from(const bridge::Bytes& preset);
};
class SkipSilence : public bridge::Processor {
public:
    explicit SkipSilence(const SkipSilenceSettings& settings = {}) : settings_(settings) {}
    void set(const SkipSilenceSettings& settings) { std::lock_guard lock(mutex_); settings_ = settings; }
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t flags = 0) override;
    void reset() override { silent_ = 0; }

private:
    std::mutex mutex_;
    SkipSilenceSettings settings_;
    double silent_ = 0; // seconds so far
};

} // namespace lv::audio
