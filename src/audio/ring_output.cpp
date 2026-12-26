#include "ring_output.h"

#include <algorithm>
#include <thread>

namespace lv::audio {

using namespace std::chrono_literals;

void RingOutput::allocate(const Format& f) {
    format_ = f;
    capacity_ = f.rate * 2 / 5;
    ring_.assign(capacity_ * f.channels, 0);
    scaled_.assign(f.channels, 0);
    applied_ = gain_;
    level_ = fadeTo_ = fadeStep_ = 1;
    written_ = read_ = skipTo_ = 0;
    running_ = draining_ = failed_ = false;
}

void RingOutput::await(size_t most) {
    size_t before = waiting();
    for (auto moved = std::chrono::steady_clock::now(); before > most;) {
        if (failed_) throw Error(failure());
        std::this_thread::sleep_for(3ms);
        const size_t now = waiting();
        if (now != before) moved = std::chrono::steady_clock::now();
        else if (std::chrono::steady_clock::now() - moved > 5s) throw Error("the sound server stopped taking audio");
        before = now;
    }
}

void RingOutput::write(const Block& block) {
    const double* in = block.samples.data();
    for (size_t left = block.frames(); left;) {
        const size_t space = capacity_ - waiting();
        if (space < std::min(left, capacity_ / 8)) {
            running_ = true; // full enough to start
            await(capacity_ - std::min(left, capacity_ / 8));
            continue;
        }
        const size_t count = std::min(left, space);
        const uint64_t at = written_.load(std::memory_order_relaxed);
        for (size_t i = 0; i < count; ++i) {
            float* to = &ring_[size_t((at + i) % capacity_) * format_.channels];
            for (uint32_t c = 0; c < format_.channels; ++c) to[c] = float(*in++);
        }
        written_.store(at + count, std::memory_order_release);
        left -= count;
    }
    if (failed_) throw Error(failure());
}

void RingOutput::drain() {
    if (waiting() || running_) {
        draining_ = running_ = true;
        await(0);
        // The server still holds the last buffers, and drops them if stopped now. Silence follows them.
        std::this_thread::sleep_for(std::chrono::duration<double>(std::clamp(deviceDelay(), 0.0, 2.0) + 0.15));
    }
    drop();
}

void RingOutput::settle() {
    for (int i = 0; i < 100 && running_ && !failed_ && waiting() && fadeTo_ == 0 && level_ > 0; ++i) std::this_thread::sleep_for(2ms);
}

// The stream goes on with silence: when one is stopped and started again, the server may lose the beginning.
void RingOutput::drop() {
    settle();
    running_ = draining_ = false;
    skipTo_.store(written_.load(), std::memory_order_release);
}

bool RingOutput::pause(bool on) {
    // The stream stays active and gets silence: stopping it would lose what the server holds.
    if (on) settle();
    running_ = !on && waiting();
    return true;
}

double RingOutput::fade(double to, double seconds) {
    if (!to && seconds > 0 && !running_) return 0;
    fadeStep_ = seconds > 0 ? float(1 / (seconds * format_.rate)) : 1;
    fadeTo_ = float(to);
    if (seconds > 0) return running_ ? seconds + std::max(0.0, deviceDelay()) : 0;
    level_ = float(to);
    return 0;
}

double RingOutput::delay() { return format_.rate ? double(waiting()) / format_.rate + (running_ ? std::max(0.0, deviceDelay()) : 0) : 0; }

} // namespace lv::audio
