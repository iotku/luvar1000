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

// What a decoder of ours can be told, as a page of the preferences shows it. The name of a setting is kept with what the user chose
struct DecoderOption {
    const char *id, *group, *name, *note;
    bool usual;
    std::vector<const char*> codecs, formats; // where it matters: as TrackInfo::codec, and by FileFormat::id
};

inline const std::vector<DecoderOption>& ffmpegOptions() {
    static const std::vector<DecoderOption> all{
        {"compression", "AC-3 and E-AC-3", "Dynamic range compression", "Makes loud and quiet parts more alike, as far as a file asks for it. Off, it plays as it was mixed.", false, {"ac3", "eac3"}, {"ac3", "matroska"}},
        {"stereo", "Surround sound", "Mix down to stereo", "For AC-3 and E-AC-3. DTS and TrueHD only have a stereo mix if the file brings one, and keep all channels otherwise.", false,
         {"ac3", "eac3", "dts", "truehd", "mlp"}, {"ac3", "dts", "matroska"}},
    };
    return all;
}

} // namespace lv::audio
