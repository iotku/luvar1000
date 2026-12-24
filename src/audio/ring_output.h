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
            for (size_t i = 0; i < count; ++i) put(i, &ring_[size_t((from + i) % capacity_) * format_.channels]);
            if (count < frames && !draining_.load(std::memory_order_relaxed)) ++underruns_;
        }
        read_.store(from + count, std::memory_order_release);
        return count;
    }
    void fail() { failed_ = true; } // from any thread; the output thread reports failure()

    virtual void activate(bool) {}      // false: nothing will be played for a while
    virtual double deviceDelay() = 0;   // seconds between the callback and the ear
    virtual std::string failure() = 0;

    Format format_;
    std::atomic<bool> failed_{false};

private:
    size_t waiting() const { return size_t(written_ - std::max(read_.load(), skipTo_.load())); }
    void await(size_t most); // until no more than that many frames are waiting

    std::vector<float> ring_;
    size_t capacity_ = 0; // frames
    std::atomic<uint64_t> written_{0}, read_{0}, skipTo_{0}; // frames since the start
    std::atomic<bool> running_{false}, draining_{false};
    std::atomic<unsigned> underruns_{0};
    bool active_ = true;
};

} // namespace lv::audio
