// Finds the songs in an Ogg stream. Each is a stream of its own that begins with its tags.
#pragma once
#include "source.h"

namespace lv::audio {

class OggSongs {
public:
    // The next piece of the data, of any size. Returns the tags of each song that begins in it.
    std::vector<Fields> add(const uint8_t* data, size_t size);

private:
    void page(size_t header, size_t segments, std::vector<Fields>& out);
    static constexpr size_t kMost = 4 << 20; // tags may hold a picture

    std::string waiting_; // not yet a whole page
    std::string packet_;
    int packets_ = -1;    // of this song so far; -1: not at the tags of one
};

Fields vorbisComment(const uint8_t* data, size_t size); // names in lower case; as far as it is whole

} // namespace lv::audio
