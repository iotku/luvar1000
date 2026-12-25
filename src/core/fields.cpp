#include "fields.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>
#include <unordered_set>

namespace lv::core {

struct Block {
    std::atomic<uint32_t> users{1};
    char* bytes() { return reinterpret_cast<char*>(this + 1); }
    static Block* make(size_t size) {
        void* memory = std::malloc(sizeof(Block) + size);
        if (!memory) throw std::bad_alloc();
        return new (memory) Block;
    }
    void release() { if (users.fetch_sub(1, std::memory_order_acq_rel) == 1) std::free(this); }
};

namespace {
// In memory a common name is one byte, 128 and up. Only the order within one run of the program matters.
constexpr std::string_view kNames[] = {
    "artist", "album artist", "albumartist", "album", "title", "tracknumber", "totaltracks", "tracktotal", "discnumber", "totaldiscs", "disctotal", "date", "year", "genre", "comment",
    "composer", "performer", "conductor", "lyricist", "arranger", "producer", "engineer", "mixer", "remixer", "label", "publisher", "organization", "catalognumber", "barcode", "isrc", "asin",
    "copyright", "encoder", "encoded by", "encodedby", "encoding", "language", "media", "mood", "bpm", "compilation", "grouping", "description", "originaldate", "originalyear", "releasetype",
    "releasestatus", "releasecountry", "script", "artists", "artistsort", "albumartistsort", "albumsort", "titlesort", "composersort", "website", "work", "source", "contact", "lyrics", "rating",
    "musicbrainz_trackid", "musicbrainz_albumid", "musicbrainz_artistid", "musicbrainz_albumartistid", "musicbrainz_releasegroupid", "musicbrainz_releasetrackid", "musicbrainz_workid",
    "musicbrainz_discid", "acoustid_id", "acoustid_fingerprint", "replaygain_track_gain", "replaygain_track_peak", "replaygain_album_gain", "replaygain_album_peak", "replaygain_reference_loudness",
    "codec", "codec_profile", "bitrate", "samplerate", "channels", "bitspersample", "discogs_release_id", "discogs_artist_id", "accurateripresult", "accurateripdiscid", "itunnorm", "itunsmpb"};
static_assert(std::size(kNames) <= 128);
constexpr char kPlain = 1;  // before a name that could be taken for such a byte
constexpr char kCommon = 2; // the next one of those in common

// Differ between the tracks of an album, as does whatever is not in the list.
bool ofTrack(std::string_view name) {
    static const std::unordered_set<std::string_view> all{"title", "titlesort", "tracknumber", "isrc", "musicbrainz_trackid", "musicbrainz_releasetrackid", "musicbrainz_workid", "acoustid_id", "acoustid_fingerprint",
                                                          "replaygain_track_gain", "replaygain_track_peak", "bitrate", "lyrics", "rating", "bpm", "mood", "accurateripresult", "itunnorm", "itunsmpb"};
    return all.count(name) != 0;
}

bool add(std::string& to, std::string_view name, std::string_view value) { // whether albums have it in common
    static const auto* codes = [] {
        auto* all = new std::unordered_map<std::string_view, char>;
        for (size_t i = 0; i < std::size(kNames); ++i) all->emplace(kNames[i], char(128 + i));
        return all;
    }();
    name = name.substr(0, name.find('\0'));
    value = value.substr(0, value.find('\0'));
    const auto code = codes->find(name);
    if (code != codes->end()) to += code->second;
    else {
        if (name.empty() || uint8_t(name[0]) >= 128 || name[0] == kPlain || name[0] == kCommon) to += kPlain;
        to.append(name) += '\0';
    }
    to.append(value) += '\0';
    return code != codes->end() && !ofTrack(name);
}
template <class F> void eachField(std::string_view s, F f) {
    for (size_t at = 0; at < s.size();) {
        const size_t middle = s.find('\0', at), end = middle == s.npos ? s.npos : s.find('\0', middle + 1);
        if (end == s.npos) break;
        f(s.substr(at, middle - at), s.substr(middle + 1, end - middle - 1));
        at = end + 1;
    }
}
uint32_t number(const char* at) { uint32_t n; std::memcpy(&n, at, 4); return n; }
} // namespace

Packed::Packed(const Packed& other) : block_(other.block_), at_(other.at_), size_(other.size_) { if (block_) block_->users.fetch_add(1, std::memory_order_relaxed); }
Packed::~Packed() { if (block_) block_->release(); }
std::string_view Packed::bytes() const { return block_ ? std::string_view(block_->bytes() + at_, size_) : std::string_view(); }
const char* Packed::at(uint32_t offset) const { return block_->bytes() + offset; }

// Each piece starts with the place of what it has in common with others.
Packed Packer::add(const std::string& common, const std::string& own) {
    const size_t needed = common.size() + own.size() + 4;
    if (needed > UINT32_MAX / 2) throw std::bad_alloc();
    if (!block_ || needed > room_ - used_) {
        finish();
        room_ = std::max(size_, uint32_t(needed));
        block_ = Block::make(room_);
    }
    uint32_t place = 0;
    if (!common.empty()) {
        const auto [at, fresh] = common_.try_emplace(common, used_);
        if (fresh) { std::memcpy(block_->bytes() + used_, common.data(), common.size()); used_ += uint32_t(common.size()); }
        place = at->second;
    }
    const uint32_t at = used_;
    std::memcpy(block_->bytes() + at, &place, 4);
    std::memcpy(block_->bytes() + at + 4, own.data(), own.size());
    used_ += uint32_t(own.size()) + 4;
    block_->users.fetch_add(1, std::memory_order_relaxed);
    return {block_, at, uint32_t(own.size()) + 4};
}
void Packer::finish() {
    if (block_) block_->release();
    block_ = nullptr;
    used_ = room_ = 0;
    common_.clear();
}

Fields Packer::fields(std::string_view packed) {
    std::string common, own, one;
    eachField(packed, [&](std::string_view name, std::string_view value) {
        one.clear();
        if (core::add(one, name, value)) { common += one; own += kCommon; }
        else own += one;
    });
    return own.empty() ? Fields() : Fields(add(common, own));
}
Path Packer::path(const std::string& path) {
    if (path.empty()) return {};
    const size_t name = path.rfind('/') + 1; // 0 if there is none
    std::string folder = path.substr(0, name);
    if (name) folder += '\0';
    return add(folder, (name ? "/" : "") + path.substr(name));
}

Fields::Fields(const List& list) {
    std::string all;
    for (auto& [name, value] : list) for (const std::string* s : {&name, &value}) all.append(*s, 0, s->find('\0')) += '\0';
    *this = unpack(all);
}
Fields Fields::unpack(std::string_view packed) { return Packer(0).fields(packed); }

Fields::Iterator Fields::begin() const {
    const auto own = bytes();
    if (own.empty()) return end();
    return {own.data() + 4, own.data() + own.size(), at(number(own.data()))};
}
Fields::Iterator Fields::end() const { const char* e = bytes().data() + bytes().size(); return {e, e, nullptr}; }

Fields::Iterator& Fields::Iterator::operator++() {
    at_ = next_;
    if (at_ == end_) return *this;
    const bool common = *next_ == kCommon;
    if (common) ++next_;
    const char*& from = common ? shared_ : next_;
    const auto text = [&] { const std::string_view s(from); from += s.size() + 1; return s; };
    if (uint8_t(*from) >= 128) field_.first = kNames[uint8_t(*from++) - 128];
    else {
        if (*from == kPlain) ++from;
        field_.first = text();
    }
    field_.second = text();
    return *this;
}
bool Fields::operator==(const Fields& other) const {
    auto a = begin(), b = other.begin();
    for (; a != end() && b != other.end(); ++a, ++b) if (*a != *b) return false;
    return a == end() && b == other.end();
}

Fields::List Fields::list() const {
    List out;
    for (auto& [name, value] : *this) out.emplace_back(name, value);
    return out;
}
void Fields::emplace_back(std::string name, std::string value) {
    List all = list();
    all.emplace_back(std::move(name), std::move(value));
    *this = Fields(all);
}
std::string Fields::pack() const {
    std::string out;
    for (auto& [name, value] : *this) for (auto s : {name, value}) out.append(s) += '\0';
    return out;
}

Path::Path(const std::string& path) { *this = Packer(0).path(path); }
std::string Path::str() const {
    const auto own = bytes();
    if (own.empty()) return {};
    if (own.size() == 4 || own[4] != '/') return std::string(own.substr(4));
    return std::string(at(number(own.data()))).append(own.substr(5));
}

} // namespace lv::core
