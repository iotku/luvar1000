// What the player knows about a track.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lv::core {

struct Track {
    std::string path;
    std::string sheet; // the .cue file this track is from, if any
    uint32_t subsong = 0;
    double start = 0, end = 0; // part of the file in seconds, for cue sheets; end 0 means the rest

    std::vector<std::pair<std::string, std::string>> tags; // lower-case names; several values repeat the name
    std::vector<std::pair<std::string, std::string>> info; // about the audio: codec, bitrate, samplerate, channels...
    double length = 0;     // seconds; 0 if unknown
    int64_t size = -1;     // bytes; -1 if unknown
    int64_t modified = 0;  // seconds since 1970
    int64_t added = 0;     // to the library; 0 if it is not in there

    std::vector<std::string> values(std::string_view tag) const;
    const std::string* information(std::string_view name) const;
    bool has(std::string_view tag) const;
};

} // namespace lv::core
