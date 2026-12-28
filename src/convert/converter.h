// Turns a track into a file of another format, with its tags and pictures.
#pragma once
#include "bridge/worker_client.h"
#include "core/track.h"
#include "encoder.h"
#include "library/tag_file.h"

#include <atomic>

namespace lv::convert {

struct Settings {
    Encoding encoding;
    uint32_t rate = 0; // 0 keeps the source's where the format allows it
    audio::ReplayGainMode replayGain;
    bool replace = false; // existing files
    std::function<std::vector<library::PictureData>(const core::Track&)> pictures{}; // of tracks that are no files here, see audio::isAddress(). From any thread
};

using Open = std::function<std::unique_ptr<audio::Source>(const audio::Track&)>;

// Several tracks are joined, without a gap and with a cue sheet in the tags that divides the file again.
// out gets its final name only once it is complete. dsp, if any, has its chain set, and must not be
// used by anyone else meanwhile. Throws; returns warnings, such as tags the new format cannot hold.
// read: called with how many tracks have been read. at: with how far it is, in seconds of the tracks; with a program as the
// encoder, the first half is making the WAV file, and the second is the program's work.
std::vector<std::string> convert(const std::vector<core::Track>& tracks, const std::string& out, const Settings& settings, const Open& open,
                                 bridge::Processor* dsp = nullptr, const std::atomic<bool>* cancel = nullptr, const std::function<void(size_t)>& read = {},
                                 const std::function<void(double)>& at = {});

// What describes them all as one: the tags they share, and the album as the title.
core::Track joined(const std::vector<core::Track>& tracks);

} // namespace lv::convert
