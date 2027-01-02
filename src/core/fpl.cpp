// The binary playlists of foobar2000, version 0.9 and newer. Their layout is not published by its makers. This follows
// the description in https://github.com/rr-/fpl_reader (fpl-format.md), and what its sample files show beyond that.
//
// Numbers are little-endian. A magic number; the size of the texts, and the texts, each ending in a zero; the
// number of tracks; the tracks. Tracks refer to a text by its offset.
#include "moved_files.h"
#include "playlists.h"
#include "text.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace lv::core {
namespace {

constexpr unsigned char kMagic[] = {0xE1, 0xA0, 0x9C, 0x91, 0xF8, 0x3C, 0x77, 0x42, 0x85, 0x2C, 0x3B, 0xCC, 0x14, 0x01, 0xD3, 0xF2};
constexpr uint32_t kHasInfo = 1, kHasMore = 4; // flags of a track; the latter adds 64 bytes nobody has explained yet

struct Damaged {};

struct Reader {
    std::string_view data;
    size_t at = 0;
    std::string_view take(size_t n) {
        if (n > data.size() - at) throw Damaged();
        at += n;
        return data.substr(at - n, n);
    }
    uint64_t number(size_t bytes) {
        const std::string_view s = take(bytes);
        uint64_t v = 0;
        for (size_t i = 0; i < bytes; ++i) v |= uint64_t(uint8_t(s[i])) << 8 * i;
        return v;
    }
    uint32_t word() { return uint32_t(number(4)); }
};

std::string text(std::string_view texts, uint32_t at) {
    const size_t end = at < texts.size() ? texts.find('\0', at) : texts.npos;
    if (end == texts.npos) throw Damaged();
    return std::string(texts.substr(at, end - at));
}

// What is known of a track: its tags, where a name may have several values, and facts about the audio.
void readInfo(std::string_view words, std::string_view texts, Track& t) {
    const size_t count = words.size() / 4;
    const auto word = [&](size_t i) { if (i >= count) throw Damaged(); Reader r{words, i * 4}; return r.word(); };
    const size_t names = word(0), facts = word(1), factsAt = word(2);
    if (names > count || facts > count || factsAt > count) throw Damaged();
    Fields::List tags, info;
    const size_t start = 3, values = start + 2 * names + 1; // a name is the number of its first value, and a text
    for (size_t i = 0; i < names; ++i) {
        const std::string name = lower(text(texts, word(start + 2 * i + 1)));
        const size_t from = word(start + 2 * i), to = word(start + 2 * i + 2); // the last is followed by the number of values
        if (from > to || to > count) throw Damaged();
        for (size_t v = from; v < to; ++v) {
            std::pair tag{name, text(texts, word(values + v))};
            if (name == "cuesheet" || tag.second.empty()) continue;
            if (name == "comment" && std::find(tags.begin(), tags.end(), tag) != tags.end()) continue; // MP3 files often hold it twice
            tags.push_back(std::move(tag));
        }
    }
    for (size_t i = 0; i < facts; ++i) info.emplace_back(lower(text(texts, word(start + factsAt + 2 * i))), text(texts, word(start + factsAt + 2 * i + 1)));
    t.tags = tags;
    t.info = info;
}

} // namespace

std::vector<Track> parseFpl(std::string_view data) {
    if (data.size() < sizeof kMagic || std::memcmp(data.data(), kMagic, sizeof kMagic)) throw std::runtime_error("not a playlist of a known version");
    try {
        Reader r{data, sizeof kMagic};
        const std::string_view texts = r.take(r.word());
        std::vector<Track> out;
        for (uint32_t left = r.word(); left; --left) {
            const uint32_t flags = r.word();
            Track t;
            std::string path = normalAddress(std::string(text(texts, r.word())));
            if (path.rfind("file://", 0) == 0) { // the rest is the path as it is, without %20 and the like
                path.erase(0, 7);
                if (!path.empty() && path[0] != '/' && !isWindowsPath(path)) path = "\\\\" + path; // server\share\...
            }
            t.path = path;
            t.setSubsong(r.word());
            if (flags & kHasInfo) {
                t.size = int64_t(r.number(8));
                if (t.size < 0) t.size = -1;
                r.take(8); // when the file was changed
                const uint64_t bits = r.number(8);
                double length;
                std::memcpy(&length, &bits, sizeof length);
                t.length = std::isfinite(length) && length > 0 ? length : 0;
                r.take(16); // ReplayGain, which is in the file as well
                readInfo(r.take(size_t(r.word()) * 4), texts, t);
                if (flags & kHasMore) r.take(64);
            }
            if (!path.empty()) out.push_back(std::move(t));
        }
        return out;
    } catch (const Damaged&) { throw std::runtime_error("the playlist is damaged, or of an unknown version"); }
}

} // namespace lv::core
