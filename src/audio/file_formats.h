// The kinds of files that FFmpeg is used for. Only a header, as the library needs it without the audio engine.
#pragma once
#include <cstring>
#include <string>
#include <string_view>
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

// How the name of a file ends, by its first bytes (64 are enough), such as "flac". Empty if they are not known
inline std::string endingOf(std::string_view head) {
    const auto has = [&](size_t at, std::string_view what) { return head.size() >= at + what.size() && head.substr(at, what.size()) == what; };
    if (has(0, "fLaC")) return "flac";
    if (has(0, "ID3")) return "mp3";
    if (has(0, "OggS")) return head.find("OpusHead") != head.npos ? "opus" : head.find("Speex") != head.npos ? "spx" : "ogg";
    if (has(4, "ftyp")) return "m4a";
    if ((has(0, "RIFF") || has(0, "RF64")) && has(8, "WAVE")) return "wav";
    if (has(0, "FORM") && has(8, "AIF")) return "aiff";
    if (has(0, "wvpk")) return "wv";
    if (has(0, "MAC ")) return "ape";
    if (has(0, "DSD ")) return "dsf";
    if (has(0, "FRM8")) return "dff";
    if (has(0, "MPCK") || has(0, "MP+")) return "mpc";
    if (has(0, "TTA1")) return "tta";
    if (has(0, "tBaK")) return "tak";
    if (has(0, "\x30\x26\xB2\x75")) return "wma";
    if (has(0, "\x1A\x45\xDF\xA3")) return "mka";
    if (head.size() > 1 && head[0] == '\xFF' && (head[1] & 0xE0) == 0xE0) return (head[1] & 0x06) ? "mp3" : "aac"; // the layer; AAC has none
    return "";
}
// The same by the name of the codec, as far as that tells: "flac" for "FLAC"
inline std::string endingFor(std::string codec) {
    for (char& c : codec) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    static constexpr const char* all[][2] = {{"flac", "flac"}, {"mp3", "mp3"}, {"vorbis", "ogg"}, {"opus", "opus"}, {"aac", "m4a"}, {"alac", "m4a"}, {"wavpack", "wv"}, {"monkey", "ape"}, {"musepack", "mpc"}, {"dsd", "dsf"}, {"wma", "wma"}, {"pcm", "wav"}};
    for (auto& [name, ending] : all) if (codec.find(name) != codec.npos) return ending;
    return "";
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
