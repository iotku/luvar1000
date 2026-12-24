// Turns a track into a file of another format, with its tags and pictures.
#pragma once
#include "bridge/worker_client.h"
#include "core/track.h"
#include "encoder.h"

#include <atomic>

namespace lv::convert {

struct Settings {
    Encoding encoding;
    uint32_t rate = 0; // 0 keeps the source's where the format allows it
    audio::ReplayGainMode replayGain;
    bool replace = false; // existing files
};

using Open = std::function<std::unique_ptr<audio::Source>(const audio::Track&)>;

// out gets its final name only once it is complete. dsp, if any, has its chain set, and must not be
// used by anyone else meanwhile. Throws; returns warnings, such as tags the new format cannot hold.
std::vector<std::string> convert(const core::Track& track, const std::string& out, const Settings& settings, const Open& open,
                                 bridge::WorkerClient* dsp = nullptr, const std::atomic<bool>* cancel = nullptr);

} // namespace lv::convert
