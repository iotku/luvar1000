#include "check.h"
#include "tags/tags.h"

#include <algorithm>
#include <random>

using namespace lv::tags;
using Data = std::vector<uint8_t>;
using namespace std::string_literals;

static void add(Data& d, const std::string& s) { d.insert(d.end(), s.begin(), s.end()); }
static void size(Data& d, size_t n, int bits, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) d.push_back(uint8_t(n >> (bits * i) & ((1u << bits) - 1)));
}
static Data id3(int version, uint8_t flags, const Data& body) {
    Data d{'I', 'D', '3', uint8_t(version), 0, flags};
    size(d, body.size(), 7, 4);
    d.insert(d.end(), body.begin(), body.end());
    return d;
}
static void frame(Data& d, const char* id, const std::string& s, int bits, uint8_t format = 0) {
    add(d, id);
    if (id[3]) { size(d, s.size(), bits, 4); d.push_back(0); d.push_back(format); }
    else size(d, s.size(), 8, 3);
    add(d, s);
}
static Fields parse(const Data& d) {
    CHECK(id3v2Size(d.data()) == d.size());
    auto f = parseId3v2(d.data(), d.size());
    CHECK(f);
    return *f;
}

int main() {
    Data v4;
    frame(v4, "TIT2", "\x03\xC3\x9C" "bung", 7);
    frame(v4, "TPE1", "\x03One\0Two\0"s, 7);
    frame(v4, "TRCK", "\0" "3/12"s, 7);
    frame(v4, "APIC", "\0image/png\0\x03\0"s + std::string(300, 'x'), 7);
    frame(v4, "TXXX", "\x03" "REPLAYGAIN_TRACK_GAIN\0-6.50 dB"s, 7);
    frame(v4, "COMM", "\x03" "eng\0hello"s, 7);
    frame(v4, "COMM", "\x03" "engiTunNORM\0junk"s, 7);
    frame(v4, "TCON", "\x03" "17"s, 7);
    frame(v4, "TALB", "\x01\xFF\0\xFE" "A\0"s, 7, 0x02); // unsynchronised
    v4.resize(v4.size() + 50);
    const Fields expected{{"title", "\xC3\x9C" "bung"}, {"artist", "One"}, {"artist", "Two"}, {"tracknumber", "3"}, {"totaltracks", "12"},
                          {"replaygain_track_gain", "-6.50 dB"}, {"comment", "hello"}, {"genre", "Rock"}, {"album", "A"}};
    CHECK(parse(id3(4, 0, v4)) == expected);

    Data plain; // plain sizes in a 2.4 tag
    frame(plain, "COMM", "\x03" "eng\0"s + std::string(200, 'c'), 8);
    frame(plain, "TIT2", "\x03T", 8);
    CHECK(parse(id3(4, 0, plain)) == (Fields{{"comment", std::string(200, 'c')}, {"title", "T"}}));

    Data v3;
    size(v3, 6, 8, 4); // extended header
    v3.resize(v3.size() + 6);
    frame(v3, "TIT2", "\x01\xFE\xFF\xD8\x3C\xDF\xB5"s, 8); // a surrogate pair, big endian
    frame(v3, "TCON", "\0(13)"s, 8);
    frame(v3, "TPE1", "\0\xE9"s, 8);
    CHECK(parse(id3(3, 0x40, v3)) == (Fields{{"title", "\xF0\x9F\x8E\xB5"}, {"genre", "Pop"}, {"artist", "\xC3\xA9"}}));

    Data v2;
    frame(v2, "TT2", "\0Old"s, 8);
    CHECK(parse(id3(2, 0, v2)) == (Fields{{"title", "Old"}}));

    Data v1(128);
    std::copy_n("TAGSong", 7, v1.begin());
    v1[126] = 7;
    v1[127] = 9;
    CHECK(*parseId3v1(v1.data(), v1.size()) == (Fields{{"title", "Song"}, {"tracknumber", "7"}, {"genre", "Metal"}}));
    v1[0] = 'x';
    CHECK(!parseId3v1(v1.data(), v1.size()));

    Data ape;
    auto item = [&](const std::string& name, const std::string& value, uint8_t kind) {
        for (int i = 0; i < 4; ++i) ape.push_back(uint8_t(value.size() >> 8 * i));
        for (uint8_t b : {kind, uint8_t(0), uint8_t(0), uint8_t(0)}) ape.push_back(b);
        add(ape, name + '\0' + value);
    };
    item("Artist", "One\0Two"s, 0);
    item("Cover Art (Front)", "binary", 2);
    item("Track", "3/12", 0);
    item("Year", "1999", 0);
    CHECK(parseApeItems(ape.data(), ape.size(), 4) ==
          (Fields{{"artist", "One"}, {"artist", "Two"}, {"tracknumber", "3"}, {"totaltracks", "12"}, {"date", "1999"}}));

    // Damaged tags must never read out of bounds; the sanitizer build checks that.
    std::mt19937 random(1);
    for (const Data& whole : {id3(4, 0, v4), id3(4, 0x80, v4), id3(3, 0xC0, v3), id3(2, 0, v2)}) {
        for (size_t n = 0; n <= whole.size(); ++n) { Data cut(whole.begin(), whole.begin() + long(n)); parseId3v2(cut.data(), n); }
        for (int i = 0; i < 20000; ++i) {
            Data d = whole;
            for (int k = 0; k < 3; ++k) d[random() % d.size()] = uint8_t(random());
            parseId3v2(d.data(), d.size());
        }
    }
    for (int i = 0; i < 20000; ++i) {
        Data d(ape.begin(), ape.begin() + long(random() % (ape.size() + 1)));
        if (!d.empty()) d[random() % d.size()] = uint8_t(random());
        parseApeItems(d.data(), d.size(), 9);
    }
    std::puts("ok");
}
