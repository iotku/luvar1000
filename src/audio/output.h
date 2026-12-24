// Where audio goes.
#pragma once
#include "source.h"

namespace lv::audio {

class Output {
public:
    virtual ~Output() = default;
    // Throws Error if the device cannot play the format. Closes what was open before.
    virtual void open(const Format& format) = 0;
    // Blocks until the device has taken everything.
    virtual void write(const Block& block) = 0;
    virtual void drain() = 0; // plays what was written, then stops
    virtual void drop() = 0;  // stops at once and forgets what was written
    virtual bool pause(bool on) = 0; // false if the device cannot
    virtual double delay() = 0;      // seconds written but not yet heard
    virtual bool exact(const Format& format) const = 0; // samples reach the device unchanged
    virtual std::string description() const = 0;
    virtual unsigned underruns() const { return 0; }
};

// device is an ALSA name: "hw:CARD=...,DEV=0" for direct access, "default" for the sound server.
std::unique_ptr<Output> openAlsa(const std::string& device);
struct AlsaDevice { std::string name, description; };
std::vector<AlsaDevice> listAlsaDevices(); // direct hardware devices only

std::string rateName(uint32_t rate); // "44.1 kHz"

// Integers of the given precision, left-justified in 32 bits. Dithers only if that loses precision.
class Quantiser {
    uint64_t random_ = 0x9E3779B97F4A7C15;
    double uniform();

public:
    void convert(const Block& in, uint32_t bits, std::vector<int32_t>& out);
};

// DSD silence that continues the marker sequence, or plain zeros.
Block silence(const Format& format, size_t frames, const Block& after);

} // namespace lv::audio
