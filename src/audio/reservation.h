// Asks the sound server to let go of a card, and keeps it away until destroyed.
// Follows the org.freedesktop.ReserveDevice1 convention that PipeWire, PulseAudio and JACK share.
#pragma once
#include <memory>
#include <string>

namespace lv::audio {

class Reservation {
public:
    // Throws Error if the holder refuses. Without a session bus there is nobody to ask, and
    // the reservation does nothing.
    explicit Reservation(int card);
    ~Reservation();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lv::audio
