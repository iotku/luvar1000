#include "cue.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace lv::audio {
namespace {

namespace fs = std::filesystem;

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

bool validUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const auto c = uint8_t(s[i++]);
        int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        if (more < 0) return false;
        for (; more; --more) if (i >= s.size() || (uint8_t(s[i++]) & 0xC0) != 0x80) return false;
    }
    return true;
}

// With or without a mark at the start: a sheet begins with a letter or a space of ASCII
bool isUtf16(const std::string& s, bool& big) {
    if (s.size() < 2) return false;
    const auto a = uint8_t(s[0]), b = uint8_t(s[1]);
    big = (a == 0xFE && b == 0xFF) || (!a && b);
    return big || (a == 0xFF && b == 0xFE) || (a && !b);
}
std::string fromUtf16(const std::string& s, bool big) {
    const auto unit = [&](size_t i) { return char32_t(uint8_t(s[i + !big]) << 8 | uint8_t(s[i + big])); };
    std::u32string out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        char32_t c = unit(i);
        if (c >= 0xD800 && c < 0xE000) {
            const char32_t next = c < 0xDC00 && i + 3 < s.size() ? unit(i + 2) : 0;
            if (next >= 0xDC00 && next < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (next - 0xDC00); i += 2; }
            else c = 0xFFFD;
        }
        if (c != 0xFEFF) out += c;
    }
    std::string text;
    for (const char32_t c : out) {
        if (c < 0x80) { text += char(c); continue; }
        const int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
        text += char((more == 1 ? 0xC0 : more == 2 ? 0xE0 : 0xF0) | c >> 6 * more);
        for (int i = more - 1; i >= 0; --i) text += char(0x80 | (c >> 6 * i & 63));
    }
    return text;
}

// Old sheets are in the ripping computer's code page, most often Windows-1252.
std::string toUtf8(std::string s) {
    if (bool big = false; isUtf16(s, big)) return fromUtf16(s, big);
    if (s.rfind("\xEF\xBB\xBF", 0) == 0) return s.substr(3);
    if (validUtf8(s)) return s;
    constexpr uint16_t high[32] = {0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                   0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                   0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};
    std::string out;
    for (const char ch : s) {
        const auto b = uint8_t(ch);
        const unsigned c = b >= 0x80 && b < 0xA0 ? high[b - 0x80] : b;
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | c >> 6); out += char(0x80 | (c & 63)); }
        else { out += char(0xE0 | c >> 12); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
    }
    return out;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}
std::string firstWord(std::string& rest) { // removes it from rest
    const size_t end = std::min(rest.find_first_of(" \t"), rest.size());
    std::string word = rest.substr(0, end);
    rest = trim(rest.substr(end));
    return word;
}
std::string unquoted(const std::string& s) {
    if (s.empty() || s[0] != '"') return s;
    return s.substr(1, std::min(s.find('"', 1), s.size()) - 1);
}

// Sheets come from Windows: names may differ in case, and the audio may have been converted since.
std::string findAudio(std::string name, const fs::path& folder) {
    std::replace(name.begin(), name.end(), '\\', '/');
    fs::path wanted = name.size() > 1 && name[1] == ':' ? folder / fs::path(name).filename() : folder / name;
    std::error_code ignored;
    if (fs::exists(wanted, ignored)) return wanted;
    const std::string file = lower(wanted.filename()), stem = lower(wanted.stem());
    std::string converted;
    for (auto& e : fs::directory_iterator(wanted.parent_path(), ignored)) {
        if (lower(e.path().filename()) == file) return e.path();
        constexpr const char* known[] = {".flac", ".wv", ".ape", ".wav", ".tta", ".tak", ".m4a", ".mp3", ".ogg", ".opus", ".aiff"};
        if (lower(e.path().stem()) == stem && std::find(std::begin(known), std::end(known), lower(e.path().extension())) != std::end(known))
            converted = e.path();
    }
    return converted.empty() ? wanted.string() : converted;
}

void set(Fields& tags, const std::string& name, const std::string& value) {
    if (value.empty()) return;
    for (auto& t : tags) if (t.first == name) { t.second = value; return; }
    tags.emplace_back(name, value);
}

class CutSource : public Source {
    std::unique_ptr<Source> inner_;
    const double start_;
    TrackInfo info_;
    int64_t end_ = INT64_MAX, position_ = 0; // samples in the whole file

public:
    CutSource(std::unique_ptr<Source> inner, const Track& t) : inner_(std::move(inner)), start_(t.start), info_(inner_->info()) {
        if (t.start > 0 || t.end > 0) {
            if (t.start > 0 && !info_.canSeek) throw Error("cannot seek in " + t.path);
            if (info_.length > 0 && t.start >= info_.length) throw Error(t.path + " ends before this track");
            const double whole = info_.length;
            if (t.end > 0) end_ = std::llround(t.end * info_.format.rate);
            info_.length = t.end > 0 && (whole <= 0 || t.end < whole) ? t.end - t.start : std::max(0.0, whole - t.start);
            if (t.start > 0) seek(0);
        }
        // What the file says of itself as one track does not hold for its parts.
        std::erase_if(info_.tags, [&](auto& tag) {
            for (const char* n : {"title", "tracknumber", "cuesheet", "replaygain_track_gain", "replaygain_track_peak"}) if (tag.first == n) return true;
            return std::any_of(t.tags.begin(), t.tags.end(), [&](auto& ours) { return ours.first == tag.first; });
        });
        info_.tags.insert(info_.tags.end(), t.tags.begin(), t.tags.end());
        info_.gain.trackGain = info_.gain.trackPeak = NAN;
        info_.gain.read(t.tags);
    }
    const TrackInfo& info() const override { return info_; }
    bool read(Block& out) override {
        if (position_ >= end_ || !inner_->read(out)) return false;
        const auto frames = int64_t(out.frames());
        if (position_ + frames > end_) out.samples.resize(size_t(end_ - position_) * out.format.channels);
        position_ += frames;
        return true;
    }
    void seek(double seconds) override {
        inner_->seek(start_ + seconds);
        position_ = std::llround((start_ + seconds) * info_.format.rate);
    }
};

} // namespace

std::vector<Track> parseCue(std::string text, const std::string& path, bool embedded) {
    struct Entry { Track track; bool audio = true, placed = false; };
    std::vector<Entry> entries;
    Fields album;
    std::map<std::string, std::string> found;
    std::string file = embedded ? path : "";
    std::istringstream lines(toUtf8(std::move(text)));
    for (std::string line; std::getline(lines, line);) {
        std::string rest = trim(line);
        std::string word = lower(firstWord(rest));
        Fields& tags = entries.empty() ? album : entries.back().track.tags;
        if (word == "rem") {
            word = lower(firstWord(rest));
            for (const char* known : {"genre", "date", "comment", "composer", "discnumber", "totaldiscs", "replaygain_track_gain",
                                      "replaygain_track_peak", "replaygain_album_gain", "replaygain_album_peak"})
                if (word == known) set(tags, word, unquoted(rest));
        } else if (word == "file" && !embedded) {
            const std::string name = !rest.empty() && rest[0] == '"' ? unquoted(rest) : trim(rest.substr(0, rest.find_last_of(" \t")));
            auto& known = found[name];
            if (known.empty()) known = findAudio(name, fs::path(path).parent_path());
            file = known;
        } else if (word == "track") {
            Entry e;
            const std::string number = firstWord(rest);
            e.audio = lower(rest) == "audio";
            set(e.track.tags, "tracknumber", number);
            entries.push_back(std::move(e));
        } else if (word == "title") {
            set(tags, entries.empty() ? "album" : "title", unquoted(rest));
        } else if (word == "performer") {
            set(tags, entries.empty() ? "album artist" : "artist", unquoted(rest));
        } else if (word == "songwriter") {
            set(tags, "composer", unquoted(rest));
        } else if (word == "index" && !entries.empty() && !entries.back().placed) {
            const std::string number = firstWord(rest);
            unsigned m = 0, s = 0, f = 0;
            if (std::atoi(number.c_str()) != 1 || std::sscanf(rest.c_str(), "%u:%u:%u", &m, &s, &f) != 3) continue;
            Entry& e = entries.back();
            e.placed = true;
            e.track.path = file;
            e.track.start = m * 60.0 + s + f / 75.0;
        }
    }
    std::vector<Track> out;
    for (size_t i = 0; i < entries.size(); ++i) {
        Entry& e = entries[i];
        if (!e.audio || !e.placed || e.track.path.empty()) continue;
        if (i + 1 < entries.size() && entries[i + 1].placed && entries[i + 1].track.path == e.track.path && entries[i + 1].track.start > e.track.start)
            e.track.end = entries[i + 1].track.start;
        for (auto& [name, value] : album) {
            const auto has = [&](const std::string& n) { return std::any_of(e.track.tags.begin(), e.track.tags.end(), [&](auto& t) { return t.first == n; }); };
            if (!has(name)) e.track.tags.emplace_back(name, value);
            if (name == "album artist" && !has("artist")) e.track.tags.emplace_back("artist", value);
        }
        out.push_back(std::move(e.track));
    }
    return out;
}

std::vector<Track> blockTracks(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::string b;
    const auto next = [&](size_t n) { b.resize(n); return bool(in.read(b.data(), std::streamsize(n))); };
    const auto number = [&](size_t at, size_t n) { uint64_t v = 0; for (size_t i = 0; i < n; ++i) v = v << 8 | uint8_t(b[at + i]); return v; };
    if (!next(4)) return {};
    if (b.compare(0, 3, "ID3") == 0) { // does not belong there, but some programs put it there
        if (!next(6)) return {};
        in.seekg(std::streamoff(number(2, 1) << 21 | number(3, 1) << 14 | number(4, 1) << 7 | number(5, 1)), std::ios::cur);
        if (!next(4)) return {};
    }
    if (b != "fLaC") return {};
    double rate = 0;
    for (bool last = false; !last && next(4);) {
        last = uint8_t(b[0]) & 0x80;
        const int kind = b[0] & 0x7F;
        const size_t size = number(1, 3);
        if (kind != 0 && kind != 5) { in.seekg(std::streamoff(size), std::ios::cur); continue; }
        if (!next(size)) return {};
        if (kind == 0) { if (size >= 13) rate = double(number(10, 3) >> 4); continue; }
        struct Part { uint64_t number, start; bool audio; };
        std::vector<Part> parts;
        size_t at = 396;
        if (rate <= 0 || size < at) return {};
        for (uint64_t left = number(395, 1); left; --left) {
            if (at + 36 > size) return {};
            Part p{number(at + 8, 1), number(at, 8), !(b[at + 21] & 0x80)};
            const uint64_t indexes = number(at + 35, 1), from = p.start;
            at += 36;
            if (at + indexes * 12 > size) return {};
            for (uint64_t i = 0; i < indexes; ++i, at += 12) if (number(at + 8, 1) == 1) p.start = from + number(at, 8);
            parts.push_back(p);
        }
        std::vector<Track> out;
        for (size_t i = 0; i + 1 < parts.size(); ++i) { // the last one is the end of the disc
            if (parts[i + 1].start <= parts[i].start) return {};
            if (!parts[i].audio) continue;
            Track t;
            t.path = path;
            t.start = double(parts[i].start) / rate;
            if (i + 2 < parts.size()) t.end = double(parts[i + 1].start) / rate;
            t.tags.emplace_back("tracknumber", (parts[i].number < 10 ? "0" : "") + std::to_string(parts[i].number)); // as in sheets
            out.push_back(std::move(t));
        }
        return out.size() > 1 ? out : std::vector<Track>{};
    }
    return {};
}

std::vector<Track> cueTracks(const std::string& path) {
    if (isAddress(path)) return {};
    if (lower(fs::path(path).extension()) == ".cue") {
        std::ifstream in(path, std::ios::binary);
        if (!in) throw Error("cannot open " + path);
        std::string text(1 << 20, '\0'); // no real sheet comes near
        in.read(text.data(), std::streamsize(text.size()));
        text.resize(size_t(in.gcount()));
        auto tracks = parseCue(std::move(text), path, false);
        if (tracks.empty()) throw Error("no playable tracks in " + path);
        return tracks;
    }
    try {
        const auto source = openNative({path});
        for (auto& [name, value] : source->info().tags) if (name == "cuesheet") if (auto tracks = parseCue(value, path, true); !tracks.empty()) return tracks;
        if (source->info().divided) return blockTracks(path);
    } catch (const Error&) {} // reported when it is played
    return {};
}

std::unique_ptr<Source> cutToTrack(std::unique_ptr<Source> source, const Track& track) {
    if (track.start <= 0 && track.end <= 0 && track.tags.empty()) return source;
    return std::make_unique<CutSource>(std::move(source), track);
}

} // namespace lv::audio
