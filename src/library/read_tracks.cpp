#include "audio/cue.h"
#include "library.h"

#include <cmath>
#include <sys/stat.h>

namespace lv::library {

std::vector<core::Track> readTracks(const std::string& path) {
    const auto source = audio::openNative({path});
    const audio::TrackInfo& i = source->info();
    core::Track whole;
    whole.path = path;
    whole.length = i.length;
    struct stat s{};
    if (stat(path.c_str(), &s) == 0) { whole.size = int64_t(s.st_size); whole.modified = int64_t(s.st_mtime); }
    const auto info = [&](const char* name, const std::string& value) { if (!value.empty() && value != "0") whole.info.emplace_back(name, value); };
    std::string codec = i.codec;
    for (char& c : codec) c = char(toupper(uint8_t(c)));
    if (codec.rfind("PCM_", 0) == 0) codec = "PCM";
    if (codec.rfind("DSD_", 0) == 0) codec = "DSD";
    info("codec", codec);
    info("samplerate", std::to_string(i.format.rate));
    info("channels", std::to_string(i.format.channels));
    info("bitspersample", std::to_string(i.format.bits));
    info("encoding", i.format.bits || codec == "PCM" || codec == "DSD" ? "lossless" : "lossy");
    if (i.length > 0 && whole.size > 0) info("bitrate", std::to_string(std::llround(double(whole.size) * 8 / i.length / 1000)));

    std::string sheet;
    for (auto& [name, value] : i.tags) if (name == "cuesheet") sheet = value;
    whole.tags = i.tags;
    std::erase_if(whole.tags, [](auto& t) { return t.first == "cuesheet"; });
    std::vector<core::Track> out;
    for (auto& part : audio::parseCue(sheet, path, true)) {
        core::Track t = whole;
        t.start = part.start;
        t.end = part.end;
        t.length = (part.end > 0 ? part.end : whole.length) - part.start;
        if (t.length <= 0) continue;
        std::erase_if(t.tags, [&](auto& tag) {
            for (const char* n : {"title", "tracknumber"}) if (tag.first == n) return true;
            for (auto& ours : part.tags) if (ours.first == tag.first) return true;
            return false;
        });
        t.tags.insert(t.tags.end(), part.tags.begin(), part.tags.end());
        out.push_back(std::move(t));
    }
    if (out.empty()) out.push_back(std::move(whole));
    return out;
}

} // namespace lv::library
