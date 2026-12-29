// Writes videos: pictures and the music that goes with them, with the graphics card's encoder where there is one.
#pragma once
#include "audio/source.h"

namespace lv::convert {

struct VideoSettings {
    int width = 1920, height = 1080, rate = 60; // both sizes even
    std::string codec = "h264";                 // or "av1": smaller, but not everything plays it
    std::string encoder;                        // of FFmpeg, whatever its codec, such as "h264_vaapi", or "software"; empty: the first that works, a graphics card's if possible
};

// The extension says what is made: .mkv keeps the music lossless, as FLAC, and .mp4 has it as AAC, which more programs play.
class VideoFile {
public:
    VideoFile(const std::string& path, const VideoSettings& settings, const audio::Format& sound); // replaces the file; throws audio::Error
    ~VideoFile();
    VideoFile(const VideoFile&) = delete;
    VideoFile& operator=(const VideoFile&) = delete;

    const std::string& encoder() const;             // that is used
    const std::vector<std::string>& refused() const; // those tried before it, and why not
    void picture(const uint32_t* pixels, size_t across); // 0xffRRGGBB; across: pixels from one row to the next
    void again();                                        // the last picture once more, which takes less time. None so far: black
    void sound(const audio::Block& block);
    void finish(); // without this the file is not complete
    struct Spent { double converting = 0, copying = 0, encoding = 0; }; // seconds: pictures as video has them, to the graphics card, and the encoder with the file
    Spent spent() const; // after finish(). The first goes on at the same time as the others

private:
    struct State;
    std::unique_ptr<State> s_;
};

// Pixels as video has them: brightness for each, and two colours for each four, side by side. BT.709, 16 to 235
void toVideo(const uint32_t* pixels, size_t across, int width, int height, uint8_t* bright, size_t brightAcross, uint8_t* colours, size_t coloursAcross);

} // namespace lv::convert
