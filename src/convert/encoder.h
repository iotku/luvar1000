// Writes audio files in the formats FFmpeg can encode.
#pragma once
#include "audio/output.h"

namespace lv::convert {

// FLAC's compression levels, as its own encoder counts them. FFmpeg has some above 8, but not all devices play what 11 and 12 make
inline constexpr int kFlacLevel = 8, kMostFlacLevel = 8;

struct Encoding {
    std::string format = "flac"; // one of formats()
    uint32_t bits = 0;           // lossless formats: 16, 24 or 32; 0 follows the source, and is 24 if that has none
    int bitrate = 0;             // lossy formats: kbit/s; 0 leaves it to quality
    double quality = -1;         // the encoder's own scale, which is the level for FLAC; -1 is our choice, meant to be transparent
    // For the format "custom", see program.h. There, bits are the most that the program takes, and 0 also lets floating point through
    std::string command, extension;
    bool plain = false; // WAV with nothing but the format and the sound, which other programs may insist on; up to 4 GB
    bool official = false; // by the program of the format's own authors instead of FFmpeg, where officialProgram() has one
};

struct FormatInfo { const char *name, *extension; bool lossless; std::vector<uint32_t> rates; }; // no rates: any
const std::vector<FormatInfo>& formats();
const FormatInfo& formatInfo(const std::string& name); // throws audio::Error
inline constexpr char kCustom[] = "custom"; // not in formats()
std::string extension(const Encoding& encoding); // with the dot. Throws audio::Error, also if a command cannot work

const char* officialProgram(const std::string& format); // null if there is none
Encoding byProgram(const Encoding& encoding);           // the same as "custom", if it is official. Throws audio::Error if there is no program for it

class Encoder { // not for "custom", nor for official ones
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
