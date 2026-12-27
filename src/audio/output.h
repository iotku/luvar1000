// Where audio goes.
#pragma once
#include "source.h"

#include <istream>

namespace lv::audio {

// The output works, but not for this format. Any other Error from an output means that nothing can be played.
struct CannotPlay : Error { using Error::Error; };

// Something that bit-perfect output needs.
struct Condition { std::string what; bool met; std::string why; }; // what: a few words. why: it is not met

class Output {
public:
    virtual ~Output() = default;
    // Closes what was open before. Returns the format to write: another rate if the device lacks
    // this one, but never for DoP. Throws CannotPlay if the device lacks what this needs.
    virtual Format open(const Format& format) = 0;
    virtual std::string rateReason() const { return "the device does not support the file's rate"; } // for another rate
    // Blocks until the device has taken everything.
    virtual void write(const Block& block) = 0;
    // Scales everything but DoP, including what is already queued as far as possible, so that a volume
    // slider is heard at once. From any thread. False if the caller has to do it before write().
    virtual bool setGain(double) { return false; }
    // Moves the level of what is heard, including what is already queued as far as possible, to 0 or 1 in that time.
    // Never touches DoP. Returns after how many seconds that is heard, if audio keeps coming; 0 if nothing is heard or it cannot, and then nothing changed when going to 0.
    virtual double fade(double /*to*/, double /*seconds*/) { return 0; }
    virtual void drain() = 0; // plays what was written, then stops
    virtual void drop() = 0;  // stops at once and forgets what was written
    virtual bool pause(bool on) = 0; // false if the device cannot
    virtual double delay() = 0;      // seconds written but not yet heard
    virtual std::vector<Condition> conditions(const Format& format) const = 0; // for samples to reach the device unchanged; the first ones matter most
    virtual std::string description() const = 0;
    virtual std::string brief() const { return description(); } // the sound server, the device, and whether we are alone there
    virtual uint32_t deviceRate() const { return 0; } // that it runs at now; 0 if that is not known
    virtual unsigned underruns() const { return 0; }
    // open() may wait for a device to come back, until this says so. Called without locks held
    std::function<bool()> unwanted = [] { return false; };
};

// device is "pipewire", "pipewire:SINK", "jack", "null" (silence, for tests) or an ALSA name: "hw:CARD=...,DEV=0" has direct access.
// Empty means the system's default, through PipeWire if it runs and ALSA otherwise.
// pipewireBuffer: samples per cycle that PipeWire is told to use, 0 to ask for a safe size within its limits, or -1 to leave it alone.
// exclusive: of PipeWire, that no other program shares the device and that its mixer leaves our volume alone, if it agrees to that.
// bits: of ALSA, no more than these reach the device; 0 for as many as it takes. DoP is left alone.
// dopOnly: DoP goes to an ALSA device as it is, even to one that takes raw DSD.
std::unique_ptr<Output> openOutput(const std::string& device, int pipewireBuffer = 0, bool exclusive = false, uint32_t bits = 0, bool dopOnly = false);
std::unique_ptr<Output> brokenOutput(const std::string& why); // fails with that when something is played
struct Device {
    std::string name, description;
    std::string card{}; // the sound card it belongs to, by ALSA's name for it; empty if to none
    bool operator==(const Device&) const = default;
};
std::vector<Device> listDevices();
// PipeWire's session manager may number the name of a sound card's sink each time it makes the sink anew, such as after
// the card was used directly: "alsa_output.X.analog-stereo.4". Only the name without that number lasts.
std::string withoutNumber(const std::string& sink); // with or without "pipewire:"
// Which of them is meant: the one called that, or else the only one that differs in the number alone. Empty if there is none.
std::string matchingSink(const std::string& name, const std::vector<std::string>& there);
bool hasPipewire(); // built with it, whether it runs or not
bool hasJack();

std::string rateName(uint32_t rate); // "44.1 kHz"

// Bits a USB device uses of each sample, from /proc/asound/cardN/streamN, as ALSA itself does not
// tell. 0 if not stated. format is ALSA's name, such as "S32_LE".
uint32_t usbBits(std::istream& description, const std::string& format, uint32_t channels, uint32_t rate);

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
