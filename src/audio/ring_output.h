// Shared by sound servers, which fetch audio from us in a real-time callback.
//
// The output thread fills a ring; the callback empties it without locks, waits or allocations.
#pragma once
#include "output.h"

#include <algorithm>
#include <atomic>

namespace lv::audio {

class RingOutput : public Output {
public:
    void write(const Block& block) final;
    void drain() final;
    void drop() final;
    bool pause(bool on) final;
    double delay() final;
    bool setGain(double factor) final { gain_ = float(factor); return true; }
    double fade(double to, double seconds) final;
    unsigned underruns() const final { return underruns_; }

protected:
    void allocate(const Format& format); // while no callback runs
    // From the callback: hands put(frame, samples) the next frames. The caller must fill in silence
    // for the rest: fewer come when paused or too late.
    template <class Put> size_t take(size_t frames, Put put) {
        const uint64_t skip = skipTo_.load(std::memory_order_acquire);
        uint64_t from = read_.load(std::memory_order_relaxed);
        if (skip > from) from = skip;
        size_t count = 0;
        if (running_.load(std::memory_order_acquire)) {
            count = size_t(std::min<uint64_t>(frames, written_.load(std::memory_order_acquire) - from));
            const float target = gain_.load(std::memory_order_relaxed), first = applied_;
            const float step = fadeStep_.load(std::memory_order_relaxed), goal = fadeTo_.load(std::memory_order_relaxed);
            const float before = level_.load(std::memory_order_relaxed);
            float level = before;
            for (size_t i = 0; i < count; ++i) {
                const float* frame = &ring_[size_t((from + i) % capacity_) * format_.channels];
                level = level < goal ? std::min(goal, level + step) : std::max(goal, level - step);
                if (first == 1 && target == 1 && level == 1) { put(i, frame); continue; }
                const float g = level * (first + (target - first) * float(i + 1) / float(count)); // no steps, which would crackle
                for (uint32_t c = 0; c < format_.channels; ++c) scaled_[c] = frame[c] * g;
                put(i, scaled_.data());
            }
            if (count) applied_ = target;
            float expected = before; // unless it was set meanwhile
            if (level != before) level_.compare_exchange_strong(expected, level, std::memory_order_relaxed);
            if (count < frames && !draining_.load(std::memory_order_relaxed)) ++underruns_;
        }
        read_.store(from + count, std::memory_order_release);
        return count;
    }
    void fail() { failed_ = true; } // from any thread; the output thread reports failure()

    virtual double deviceDelay() = 0;   // seconds between the callback and the ear
    virtual std::string failure() = 0;

    Format format_;
    std::atomic<bool> failed_{false};

private:
    size_t waiting() const { return size_t(written_ - std::max(read_.load(), skipTo_.load())); }
    void settle(); // until a fade to silence got there: the server may fetch audio late, and cutting it off then would click
    void await(size_t most); // until no more than that many frames are waiting

    std::vector<float> ring_;
    std::vector<float> scaled_; // one frame
    std::atomic<float> gain_{1};
    float applied_ = 1; // callback only
    std::atomic<float> level_{1}, fadeTo_{1}, fadeStep_{1}; // of fade(): now, where it is heading, and by how much per frame
    size_t capacity_ = 0; // frames
    std::atomic<uint64_t> written_{0}, read_{0}, skipTo_{0}; // frames since the start
    std::atomic<bool> running_{false}, draining_{false};
    std::atomic<unsigned> underruns_{0};
};

} // namespace lv::audio
