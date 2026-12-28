#include "audio/cue.h"
#include "library.h"
#include "tag_file.h"

#include <cmath>
#include <sys/stat.h>

namespace lv::library {

core::Fields about(const audio::TrackInfo& i, double bitrate) {
    core::Fields::List about;
    const auto info = [&](const char* name, const std::string& value) { if (!value.empty() && value != "0") about.emplace_back(name, value); };
    std::string codec = i.codec;
    for (char& c : codec) c = char(toupper(uint8_t(c)));
    if (codec.rfind("PCM_", 0) == 0) codec = "PCM";
    if (codec.rfind("DSD_", 0) == 0) codec = "DSD";
    info("codec", codec);
    info("samplerate", std::to_string(i.format.rate));
    info("channels", std::to_string(i.format.channels));
    if (const uint32_t mask = i.format.mask; mask && mask != audio::defaultMask(i.format.channels)) { // the usual ones need no memory
        static const char* const speakers[] = {"FL", "FR", "FC", "LFE", "BL", "BR", "FLC", "FRC", "BC", "SL", "SR", "TC", "TFL", "TFC", "TFR", "TBL", "TBC", "TBR"};
        std::string names;
        for (size_t n = 0; n < std::size(speakers); ++n) if (mask >> n & 1) (names += names.empty() ? "" : " ") += speakers[n];
        info("channel_mask", names);
    }
    info("bitspersample", std::to_string(i.format.bits));
    info("encoding", i.format.bits || codec == "PCM" || codec == "DSD" ? "lossless" : "lossy");
    if (bitrate > 0) info("bitrate", std::to_string(std::llround(bitrate)));
    else for (auto& [name, value] : i.tech) if (name == "bitrate") info("bitrate", value);
    return about;
}

namespace {

// The whole file as one track. A cue sheet in its tags goes to sheet. divided: see TrackInfo
core::Track wholeFile(const std::string& path, std::string* sheet, bool* divided, const std::function<bool()>& cancelled = {}) {
    audio::Track which{path};
    which.cancelled = cancelled;
    const auto source = audio::openNative(which);
    const audio::TrackInfo& i = source->info();
    if (divided) *divided = i.divided;
    core::Track t;
    t.path = path;
    t.length = i.length;
    struct stat s{};
    if (stat(path.c_str(), &s) == 0) { t.size = int64_t(s.st_size); t.modified = int64_t(s.st_mtime); }
    t.info = about(i, t.length > 0 && t.size > 0 ? double(t.size) * 8 / t.length / 1000 : 0);

    // TagLib keeps several values of a field apart; FFmpeg knows more formats.
    core::Fields::List tags;
    if (auto found = audio::isStream(path) ? std::nullopt : readTags(path); found && !found->empty()) tags = std::move(*found);
    else tags = i.tags;
    std::erase_if(tags, [&](auto& tag) {
        if (tag.first != "cuesheet") return false;
        if (sheet) *sheet = tag.second;
        return true;
    });
    t.tags = tags;
    return t;
}

// False if the part lies outside the file.
bool cut(core::Track& t, const audio::Track& part) {
    t.start = part.start;
    t.end = part.end;
    if (t.length > 0) t.length = (part.end > 0 ? std::min(part.end, t.length) : t.length) - part.start;
    else if (part.end > 0) t.length = part.end - part.start;
    if (t.length <= 0) return false;
    // What the file says of itself as one track does not hold for its parts.
    core::Fields::List tags = t.tags;
    std::erase_if(tags, [&](auto& tag) {
        for (const char* n : {"title", "tracknumber", "replaygain_track_gain", "replaygain_track_peak"}) if (tag.first == n) return true;
        for (auto& ours : part.tags) if (ours.first == tag.first) return true;
        return false;
    });
    tags.insert(tags.end(), part.tags.begin(), part.tags.end());
    t.tags = tags;
    return true;
}

} // namespace

std::vector<core::Track> readAddress(const std::string& path, const std::function<bool()>& cancelled) { return {wholeFile(path, nullptr, nullptr, cancelled)}; }

std::vector<core::Track> readTracks(const std::string& path) {
    std::vector<core::Track> out;
    if (path.size() > 4 && core::compareNatural(path.substr(path.size() - 4), ".cue") == 0) {
        std::map<std::string, core::Track> files;
        for (auto& part : audio::cueTracks(path)) {
            auto file = files.find(part.path);
            if (file == files.end()) file = files.emplace(part.path, wholeFile(part.path, nullptr, nullptr)).first;
            core::Track t = file->second;
            t.sheet = path;
            if (cut(t, part)) out.push_back(std::move(t));
        }
        return out;
    }
    std::string sheet;
    bool divided = false;
    core::Track whole = wholeFile(path, &sheet, &divided);
    auto parts = audio::parseCue(sheet, path, true); // has names, which the block has not
    if (parts.empty() && divided) parts = audio::blockTracks(path);
    for (auto& part : parts) if (core::Track t = whole; cut(t, part)) out.push_back(std::move(t));
    if (out.empty()) out.push_back(std::move(whole));
    return out;
}

} // namespace lv::library
