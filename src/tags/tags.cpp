#include "tags.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace lv::tags {
namespace {

constexpr const char* kGenres[] = {
    "Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop", "Jazz", "Metal", "New Age", "Oldies",
    "Other", "Pop", "R&B", "Rap", "Reggae", "Rock", "Techno", "Industrial", "Alternative", "Ska", "Death Metal", "Pranks",
    "Soundtrack", "Euro-Techno", "Ambient", "Trip-Hop", "Vocal", "Jazz+Funk", "Fusion", "Trance", "Classical", "Instrumental",
    "Acid", "House", "Game", "Sound Clip", "Gospel", "Noise", "Alternative Rock", "Bass", "Soul", "Punk", "Space", "Meditative",
    "Instrumental Pop", "Instrumental Rock", "Ethnic", "Gothic", "Darkwave", "Techno-Industrial", "Electronic", "Pop-Folk",
    "Eurodance", "Dream", "Southern Rock", "Comedy", "Cult", "Gangsta", "Top 40", "Christian Rap", "Pop/Funk", "Jungle",
    "Native American", "Cabaret", "New Wave", "Psychedelic", "Rave", "Showtunes", "Trailer", "Lo-Fi", "Tribal", "Acid Punk",
    "Acid Jazz", "Polka", "Retro", "Musical", "Rock & Roll", "Hard Rock"};

struct Name { const char *v3, *v2, *field; };
constexpr Name kNames[] = {
    {"TIT2", "TT2", "title"}, {"TPE1", "TP1", "artist"}, {"TALB", "TAL", "album"}, {"TPE2", "TP2", "album artist"},
    {"TRCK", "TRK", "tracknumber"}, {"TPOS", "TPA", "discnumber"}, {"TDRC", "", "date"}, {"TYER", "TYE", "date"},
    {"TCON", "TCO", "genre"}, {"TCOM", "TCM", "composer"}, {"TPE3", "TP3", "conductor"}, {"TPE4", "TP4", "remixed by"},
    {"TEXT", "TXT", "lyricist"}, {"TPUB", "TPB", "publisher"}, {"TCOP", "TCR", "copyright"}, {"TENC", "TEN", "encoded by"},
    {"TBPM", "TBP", "bpm"}, {"TSRC", "TRC", "isrc"}, {"TIT1", "TT1", "content group"}, {"TIT3", "TT3", "subtitle"},
    {"TDOR", "", "original release date"}, {"TORY", "TOR", "original release date"}, {"TSOP", "", "artistsortorder"},
    {"TSOA", "", "albumsortorder"}, {"TSOT", "", "titlesortorder"}, {"TSO2", "", "albumartistsortorder"}};

struct Bytes { const uint8_t* p; size_t n; };

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint32_t le32(const uint8_t* p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; }
uint32_t syncsafe(const uint8_t* p) { return uint32_t(p[0] & 127) << 21 | uint32_t(p[1] & 127) << 14 | uint32_t(p[2] & 127) << 7 | (p[3] & 127u); }
bool isSyncsafe(const uint8_t* p) { return !((p[0] | p[1] | p[2] | p[3]) & 128); }

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

void append(std::string& s, uint32_t c) {
    if (c < 0x80) { s += char(c); return; }
    if (c < 0x800) s += char(0xC0 | c >> 6);
    else {
        if (c < 0x10000) s += char(0xE0 | c >> 12);
        else { s += char(0xF0 | c >> 18); s += char(0x80 | (c >> 12 & 63)); }
        s += char(0x80 | (c >> 6 & 63));
    }
    s += char(0x80 | (c & 63));
}

bool validUtf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const auto c = uint8_t(s[i++]);
        const int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        if (more < 0) return false;
        for (int k = 0; k < more; ++k) if (i == s.size() || (uint8_t(s[i++]) & 0xC0) != 0x80) return false;
    }
    return true;
}

std::string fromLatin1(Bytes b) {
    std::string s;
    for (size_t i = 0; i < b.n; ++i) append(s, b.p[i]);
    return s;
}

std::string fromUtf16(Bytes b, bool big) {
    if (b.n >= 2 && ((b.p[0] == 0xFF && b.p[1] == 0xFE) || (b.p[0] == 0xFE && b.p[1] == 0xFF))) {
        big = b.p[0] == 0xFE;
        b = {b.p + 2, b.n - 2};
    }
    auto unit = [&](size_t i) { return uint32_t(big ? b.p[i] << 8 | b.p[i + 1] : b.p[i + 1] << 8 | b.p[i]); };
    std::string s;
    for (size_t i = 0; i + 1 < b.n; i += 2) {
        uint32_t c = unit(i);
        if (c >= 0xD800 && c < 0xE000) {
            const uint32_t next = c < 0xDC00 && i + 3 < b.n ? unit(i + 2) : 0;
            if (next >= 0xDC00 && next < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (next - 0xDC00); i += 2; }
            else c = 0xFFFD;
        }
        append(s, c);
    }
    return s;
}

// Text in one of the four ID3v2 encodings.
struct Text {
    uint8_t encoding;
    Bytes rest;

    std::string decode(Bytes b) const {
        if (encoding == 1 || encoding == 2) return fromUtf16(b, encoding == 2);
        std::string raw(reinterpret_cast<const char*>(b.p), b.n);
        return encoding == 3 && validUtf8(raw) ? raw : fromLatin1(b);
    }
    // Up to the terminator, which is consumed.
    std::string next() {
        const size_t width = encoding == 1 || encoding == 2 ? 2 : 1;
        size_t i = 0;
        while (i + width <= rest.n && !(rest.p[i] == 0 && (width == 1 || rest.p[i + 1] == 0))) i += width;
        std::string s = decode({rest.p, std::min(i, rest.n)});
        const size_t used = std::min(i + width, rest.n);
        rest = {rest.p + used, rest.n - used};
        return s;
    }
    std::vector<std::string> all() {
        std::vector<std::string> values;
        while (rest.n) if (auto s = next(); !s.empty()) values.push_back(std::move(s));
        return values;
    }
};

std::string genre(const std::string& s) {
    std::string number = s;
    if (s.size() > 2 && s[0] == '(') {
        const size_t close = s.find(')');
        if (close == std::string::npos) return s;
        if (close + 1 < s.size()) return s.substr(close + 1); // "(17)Rock"
        number = s.substr(1, close - 1);
    }
    if (number.empty() || number.size() > 3 || number.find_first_not_of("0123456789") != std::string::npos) return s;
    const auto n = size_t(std::stoi(number));
    return n < std::size(kGenres) ? kGenres[n] : s;
}

void addNumber(Fields& out, const char* name, const char* total, const std::string& s) {
    const size_t slash = s.find('/');
    if (slash != 0) out.emplace_back(name, s.substr(0, slash));
    if (slash != std::string::npos && slash + 1 < s.size()) out.emplace_back(total, s.substr(slash + 1));
}

void addFrame(Fields& out, const std::string& id, Bytes b) {
    if (!b.n) return;
    Text text{b.p[0], {b.p + 1, b.n - 1}};
    const bool comment = id == "COMM" || id == "COM", lyrics = id == "USLT" || id == "ULT";
    if (comment || lyrics) {
        if (text.rest.n < 3) return;
        text.rest = {text.rest.p + 3, text.rest.n - 3}; // language
        const std::string about = text.next();
        if (about.rfind("iTun", 0) == 0) return; // encoder data, not for people
        std::string name = comment ? "comment" : "unsynced lyrics";
        if (!about.empty()) name += " " + lower(about);
        for (auto& v : text.all()) out.emplace_back(name, v);
        return;
    }
    if (id[0] != 'T') return;
    if (id == "TXXX" || id == "TXX") {
        const std::string name = lower(text.next());
        if (!name.empty()) for (auto& v : text.all()) out.emplace_back(name, v);
        return;
    }
    auto known = std::find_if(std::begin(kNames), std::end(kNames), [&](const Name& n) { return id == n.v3 || id == n.v2; });
    const std::string name = known == std::end(kNames) ? lower(id) : known->field;
    for (auto& v : text.all()) {
        if (name == "tracknumber") addNumber(out, "tracknumber", "totaltracks", v);
        else if (name == "discnumber") addNumber(out, "discnumber", "totaldiscs", v);
        else out.emplace_back(name, name == "genre" ? genre(v) : v);
    }
}

std::vector<uint8_t> undoUnsync(Bytes b) {
    std::vector<uint8_t> out;
    out.reserve(b.n);
    for (size_t i = 0; i < b.n; ++i) {
        out.push_back(b.p[i]);
        if (b.p[i] == 0xFF && i + 1 < b.n && b.p[i + 1] == 0) ++i;
    }
    return out;
}

bool isFrameId(const uint8_t* p, size_t n) {
    return std::all_of(p, p + n, [](uint8_t c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); });
}

} // namespace

size_t id3v2Size(const uint8_t* h) {
    if (memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4 || h[4] == 0xFF || !isSyncsafe(h + 6)) return 0;
    const bool footer = h[3] == 4 && (h[5] & 0x10);
    return kId3v2HeaderSize + syncsafe(h + 6) + (footer ? 10 : 0);
}

std::optional<Fields> parseId3v2(const uint8_t* data, size_t size) {
    if (size < kId3v2HeaderSize || !id3v2Size(data)) return std::nullopt;
    const int version = data[3];
    const bool unsync = (data[5] & 0x80) != 0;
    Bytes b{data + kId3v2HeaderSize, std::min<size_t>(size - kId3v2HeaderSize, syncsafe(data + 6))};
    Fields out;
    if (version == 2 && (data[5] & 0x40)) return out; // compressed; nobody defined how
    std::vector<uint8_t> plain;
    if (unsync && version < 4) { plain = undoUnsync(b); b = {plain.data(), plain.size()}; }
    size_t at = 0;
    if (version > 2 && (data[5] & 0x40)) {
        if (b.n < 4) return out;
        at = version == 3 ? size_t(be32(b.p)) + 4 : syncsafe(b.p);
    }

    const size_t idSize = version == 2 ? 3 : 4, header = version == 2 ? 6 : 10;
    while (at < b.n && b.n - at > header && isFrameId(b.p + at, idSize)) {
        const uint8_t* h = b.p + at;
        const size_t left = b.n - at - header;
        size_t length = version == 2 ? size_t(h[3] << 16 | h[4] << 8 | h[5]) : version == 3 ? be32(h + 4) : syncsafe(h + 4);
        if (version == 4 && length != be32(h + 4)) {
            // Some programs wrote plain sizes. Trust whichever leads to another frame or padding.
            auto fits = [&](size_t n) { return n == left || (n < left && (h[header + n] == 0 || (left - n >= 4 && isFrameId(h + header + n, 4)))); };
            if (!isSyncsafe(h + 4) || (!fits(length) && fits(be32(h + 4)))) length = be32(h + 4);
        }
        if (length > left) break;
        Bytes frame{h + header, length};
        at += header + length;

        const uint8_t format = version == 2 ? 0 : h[9];
        const bool packed = version == 3 ? (format & 0xC0) != 0 : (format & 0x0C) != 0; // compressed or encrypted
        if (packed) continue;
        size_t extra = 0;
        if (version == 3 && (format & 0x20)) extra = 1;
        if (version == 4) extra = ((format & 0x40) ? 1u : 0u) + ((format & 0x01) ? 4u : 0u);
        if (extra > frame.n) continue;
        frame = {frame.p + extra, frame.n - extra};
        std::vector<uint8_t> fixed;
        if (version == 4 && (unsync || (format & 0x02))) { fixed = undoUnsync(frame); frame = {fixed.data(), fixed.size()}; }
        addFrame(out, std::string(reinterpret_cast<const char*>(h), idSize), frame);
    }
    return out;
}

std::optional<Fields> parseId3v1(const uint8_t* d, size_t size) {
    if (size != kId3v1Size || memcmp(d, "TAG", 3)) return std::nullopt;
    Fields out;
    auto add = [&](const char* name, size_t at, size_t n) {
        size_t end = 0;
        while (end < n && d[at + end]) ++end;
        while (end && d[at + end - 1] == ' ') --end;
        if (end) out.emplace_back(name, fromLatin1({d + at, end}));
    };
    const bool numbered = d[125] == 0 && d[126] != 0;
    add("title", 3, 30);
    add("artist", 33, 30);
    add("album", 63, 30);
    add("date", 93, 4);
    add("comment", 97, numbered ? 28 : 30);
    if (numbered) out.emplace_back("tracknumber", std::to_string(d[126]));
    if (d[127] < std::size(kGenres)) out.emplace_back("genre", kGenres[d[127]]);
    return out;
}

std::optional<ApeFooter> parseApeFooter(const uint8_t* f) {
    if (memcmp(f, "APETAGEX", 8) || (le32(f + 20) & 0x20000000)) return std::nullopt; // a header, not a footer
    ApeFooter r{le32(f + 12), le32(f + 16)};
    if (r.size < kApeFooterSize) return std::nullopt;
    return r;
}

Fields parseApeItems(const uint8_t* data, size_t size, uint32_t items) {
    Fields out;
    for (size_t at = 0; items && size - at > 8; --items) {
        const size_t length = le32(data + at);
        const uint32_t kind = le32(data + at + 4) >> 1 & 3; // 0 is text
        at += 8;
        const auto* end = static_cast<const uint8_t*>(memchr(data + at, 0, size - at));
        if (!end) break;
        std::string name = lower({reinterpret_cast<const char*>(data + at), size_t(end - data) - at});
        at = size_t(end - data) + 1;
        if (length > size - at) break;
        if (kind == 0) {
            if (name == "year") name = "date";
            Text text{3, {data + at, length}};
            for (auto& v : text.all()) {
                if (name == "track") addNumber(out, "tracknumber", "totaltracks", v);
                else if (name == "disc") addNumber(out, "discnumber", "totaldiscs", v);
                else out.emplace_back(name, v);
            }
        }
        at += length;
    }
    return out;
}

} // namespace lv::tags
