// The kinds of files that FFmpeg is used for. Only a header, as the library needs it without the audio engine.
#pragma once
#include <vector>

namespace lv::audio {

struct FileFormat { const char *id, *name; std::vector<const char*> extensions; };

inline const std::vector<FileFormat>& ffmpegFormats() {
    static const std::vector<FileFormat> all{
        {"flac", "FLAC", {"flac"}}, {"mpeg", "MPEG audio (MP3, MP2)", {"mp3", "mp2"}}, {"mp4", "MP4 (AAC, ALAC)", {"m4a", "m4b", "mp4"}},
        {"aac", "Raw AAC", {"aac"}}, {"ogg", "Ogg (Vorbis, Opus, Speex)", {"ogg", "oga", "opus", "spx"}}, {"wav", "WAV", {"wav", "w64", "rf64"}},
        {"aiff", "AIFF", {"aif", "aiff", "aifc"}}, {"wavpack", "WavPack", {"wv"}}, {"ape", "Monkey's Audio", {"ape"}}, {"wma", "WMA", {"wma", "asf"}},
        {"dsd", "DSD (DSF, DFF)", {"dsf", "dff"}}, {"musepack", "Musepack", {"mpc", "mp+", "mpp"}}, {"tta", "TTA", {"tta"}}, {"tak", "TAK", {"tak"}},
        {"ac3", "AC-3", {"ac3"}}, {"dts", "DTS", {"dts"}}, {"matroska", "Matroska audio", {"mka"}}, {"caf", "CAF", {"caf"}}, {"au", "AU", {"au", "snd"}}, {"shorten", "Shorten", {"shn"}},
    };
    return all;
}

} // namespace lv::audio
