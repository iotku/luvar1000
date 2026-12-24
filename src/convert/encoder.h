// Writes audio files in the formats FFmpeg can encode.
#pragma once
#include "audio/output.h"

namespace lv::convert {

struct Encoding {
    std::string format = "flac"; // one of formats()
    uint32_t bits = 0;           // lossless formats: 16, 24 or 32; 0 follows the source, and is 24 if that has none
    int bitrate = 0;             // lossy formats: kbit/s; 0 leaves it to quality
    double quality = -1;         // the encoder's own scale; -1 is our choice, meant to be transparent
};

struct FormatInfo { const char *name, *extension; bool lossless; std::vector<uint32_t> rates; }; // no rates: any
const std::vector<FormatInfo>& formats();
const FormatInfo& formatInfo(const std::string& name); // throws audio::Error

class Encoder {
public:
    Encoder(const std::string& path, const Encoding& encoding, const audio::Format& in); // replaces the file
    ~Encoder();
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;

    void write(const audio::Block& block); // in the format given; bits may be lower
    void finish();                         // without this the file is not complete

private:
    struct State;
    std::unique_ptr<State> s_;
};

} // namespace lv::convert
