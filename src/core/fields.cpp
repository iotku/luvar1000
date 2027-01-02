#include "fields.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>
#include <unordered_set>

namespace lv::core {

struct alignas(8) Block {
    std::atomic<uint32_t> users{1};
    uint32_t pad{0};
    char* bytes() { return reinterpret_cast<char*>(this) + sizeof(Block); }
    static Block* make(size_t size) {
        void* memory = std::malloc(sizeof(Block) + size);
        if (!memory) throw std::bad_alloc();
        return new (memory) Block;
    }
    void release() {
        if (users.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            this->~Block();
            std::free(this);
        }
    }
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
    "codec", "codec_profile", "bitrate", "samplerate", "channels", "bitspersample", "discogs_release_id", "discogs_artist_id", "accurateripresult", "accurateripdiscid", "itunnorm", "itunsmpb",
    "navidrome_starred", "navidrome_rating", "navidrome_play_count", "navidrome_last_played", "movementname", "movementnumber", "movementtotal"};
static_assert(std::size(kNames) <= 128);
static_assert([] {
    for (size_t i = 0; i < std::size(kNames); ++i) {
        if (kNames[i].empty()) return false;
        for (size_t j = i + 1; j < std::size(kNames); ++j)
            if (kNames[i] == kNames[j]) return false;
    }
    return true;
}());
constexpr char kPlain = 1;  // before a name that could be taken for a control or known-name byte
constexpr char kCommon = 2; // the next one of those in common
constexpr char kRef = 3;    // 2-byte uint16_t offset in Block::bytes() of an encoded field
constexpr uint16_t kLargeHeader = 0xFFFF;

// Differ between the tracks of an album, as does whatever is not in the list.
bool ofTrack(std::string_view name) {
    static const std::unordered_set<std::string_view> all{"title", "titlesort", "tracknumber", "isrc", "musicbrainz_trackid", "musicbrainz_releasetrackid", "musicbrainz_workid", "acoustid_id", "acoustid_fingerprint",
                                                          "replaygain_track_gain", "replaygain_track_peak", "bitrate", "lyrics", "rating", "bpm", "mood", "accurateripresult", "itunnorm", "itunsmpb",
                                                          "navidrome_rating", "navidrome_play_count", "navidrome_last_played"};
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
        if (name.empty() || uint8_t(name[0]) >= 128 || uint8_t(name[0]) <= uint8_t(kRef)) to += kPlain;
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
uint16_t read16(const char* at) { uint16_t n; std::memcpy(&n, at, 2); return n; }
uint32_t read32(const char* at) { uint32_t n; std::memcpy(&n, at, 4); return n; }
void write16(char* at, uint16_t n) { std::memcpy(at, &n, 2); }
void write32(char* at, uint32_t n) { std::memcpy(at, &n, 4); }

struct Header {
    uint32_t self;
    uint32_t common;
    uint32_t size; // 4 (compact) or 12 (large)
};
Header readHeader(const char* p) {
    const uint16_t first = read16(p);
    if (first != kLargeHeader) return {first, read16(p + 2), 4};
    return {read32(p + 4), read32(p + 8), 12};
}
std::string wholeKey(char kind, uint32_t commonAt, std::string_view own) {
    std::string key;
    key.resize(5 + own.size());
    key[0] = kind;
    write32(key.data() + 1, commonAt);
    if (!own.empty()) std::memcpy(key.data() + 5, own.data(), own.size());
    return key;
}
} // namespace

Packed::Packed(const Packed& other) : ptr_(other.ptr_) { if (ptr_) block()->users.fetch_add(1, std::memory_order_relaxed); }
Packed::~Packed() { if (ptr_) block()->release(); }
const char* Packed::base() const { return ptr_ ? ptr_ - readHeader(ptr_).self : nullptr; }
Block* Packed::block() const { return ptr_ ? std::launder(reinterpret_cast<Block*>(const_cast<char*>(base() - sizeof(Block)))) : nullptr; }
const char* Packed::own() const { return ptr_ ? ptr_ + readHeader(ptr_).size : nullptr; }
const char* Packed::shared() const {
    if (!ptr_) return nullptr;
    const Header h = readHeader(ptr_);
    return (ptr_ - h.self) + h.common;
}

Packed Packer::writeEntry(uint32_t commonAt, std::string_view own) {
    char* const base = block_->bytes();
    const uint32_t selfAt = used_;
    const bool compact = selfAt < kLargeHeader && commonAt < kLargeHeader;
    const uint32_t headerSize = compact ? 4u : 12u;
    if (compact) {
        write16(base + selfAt, uint16_t(selfAt));
        write16(base + selfAt + 2, uint16_t(commonAt));
    } else {
        write16(base + selfAt, kLargeHeader);
        write16(base + selfAt + 2, 0);
        write32(base + selfAt + 4, selfAt);
        write32(base + selfAt + 8, commonAt);
    }
    if (!own.empty()) std::memcpy(base + selfAt + headerSize, own.data(), own.size());
    base[selfAt + headerSize + own.size()] = '\0';
    used_ += headerSize + uint32_t(own.size()) + 1u;
    if (own.size() <= 128) whole_.try_emplace(wholeKey(0, commonAt, own), selfAt);
    block_->users.fetch_add(1, std::memory_order_relaxed);
    return Packed(base + selfAt);
}
void Packer::finish() {
    if (block_) block_->release();
    block_ = nullptr;
    used_ = room_ = 0;
    common_.clear();
    folders_.clear();
    fieldPool_.clear();
    whole_.clear();
}

Fields Packer::fields(std::string_view packed) {
    std::string commonKey, rawOwn, one;
    std::vector<std::pair<size_t, size_t>> commonRanges, ownRanges;
    eachField(packed, [&](std::string_view name, std::string_view value) {
        one.clear();
        if (core::add(one, name, value)) {
            commonRanges.emplace_back(commonKey.size(), one.size());
            commonKey += one;
            ownRanges.emplace_back(rawOwn.size(), 0);
            rawOwn += kCommon;
        } else {
            ownRanges.emplace_back(rawOwn.size(), one.size());
            rawOwn += one;
        }
    });
    if (rawOwn.empty()) return {};

    if (commonKey.size() > UINT32_MAX / 2 || rawOwn.size() > UINT32_MAX / 2) throw std::bad_alloc();
    const size_t freshHeader = commonKey.size() < kLargeHeader ? 4 : 12;
    const size_t freshNeeded = commonKey.size() + freshHeader + rawOwn.size() + 1;
    if (freshNeeded > UINT32_MAX / 2) throw std::bad_alloc();

    uint32_t commonAt = 0;
    bool hasCommon = commonKey.empty();
    bool fits = false;
    if (block_) {
        if (!hasCommon) {
            if (const auto it = common_.find(commonKey); it != common_.end()) {
                commonAt = it->second;
                hasCommon = true;
            }
        }
        if (hasCommon && rawOwn.size() <= 128) {
            if (const auto w = whole_.find(wholeKey(1, commonAt, rawOwn)); w != whole_.end()) {
                block_->users.fetch_add(1, std::memory_order_relaxed);
                return Fields(Packed(block_->bytes() + w->second));
            }
        }
        const size_t maxCommonBytes = hasCommon ? 0 : commonKey.size();
        const size_t maxCommonAt = hasCommon ? size_t(commonAt) : size_t(used_);
        const size_t maxSelfAt = size_t(used_) + maxCommonBytes;
        const size_t maxHeader = (maxSelfAt < kLargeHeader && maxCommonAt < kLargeHeader) ? 4 : 12;
        const size_t needed = maxCommonBytes + maxHeader + rawOwn.size() + 1;
        fits = needed <= size_t(room_ - used_);
    }

    if (!fits) {
        finish();
        room_ = std::max(size_, uint32_t(freshNeeded));
        block_ = Block::make(room_);
        commonAt = 0;
        hasCommon = commonKey.empty();
    }

    char* const base = block_->bytes();
    std::string lookup;
    const auto emitField = [&](std::string_view f) {
        if (f.size() > 3) {
            lookup.assign(f);
            if (const auto it = fieldPool_.find(lookup); it != fieldPool_.end()) {
                base[used_] = kRef;
                write16(base + used_ + 1, uint16_t(it->second));
                used_ += 3;
                return;
            }
        }
        const uint32_t pos = used_;
        std::memcpy(base + pos, f.data(), f.size());
        used_ += uint32_t(f.size());
        if (f.size() > 3 && pos < kLargeHeader) fieldPool_.try_emplace(std::move(lookup), pos);
    };

    if (!hasCommon) {
        commonAt = used_;
        for (const auto& [off, len] : commonRanges) emitField(std::string_view(commonKey).substr(off, len));
        common_.try_emplace(std::move(commonKey), commonAt);
    }

    const uint32_t selfAt = used_;
    const bool compact = selfAt < kLargeHeader && commonAt < kLargeHeader;
    const uint32_t headerSize = compact ? 4u : 12u;
    if (compact) {
        write16(base + selfAt, uint16_t(selfAt));
        write16(base + selfAt + 2, uint16_t(commonAt));
    } else {
        write16(base + selfAt, kLargeHeader);
        write16(base + selfAt + 2, 0);
        write32(base + selfAt + 4, selfAt);
        write32(base + selfAt + 8, commonAt);
    }
    used_ += headerSize;

    for (const auto& [off, len] : ownRanges) {
        if (len == 0) base[used_++] = kCommon;
        else emitField(std::string_view(rawOwn).substr(off, len));
    }
    base[used_++] = '\0';

    if (rawOwn.size() <= 128) whole_.try_emplace(wholeKey(1, commonAt, rawOwn), selfAt);
    block_->users.fetch_add(1, std::memory_order_relaxed);
    return Fields(Packed(base + selfAt));
}
Path Packer::path(const std::string& path) {
    std::string_view p = path;
    p = p.substr(0, p.find('\0'));
    if (p.empty()) return {};
    const size_t name = p.rfind('/') + 1; // 0 if there is none
    std::string folder;
    if (name) {
        folder.reserve(name + 1);
        folder.append(p.substr(0, name));
        folder += '\0';
    }
    std::string own;
    own.reserve((name ? 1 : 0) + (p.size() - name));
    if (name) own += '/';
    own.append(p.substr(name));

    if (folder.size() > UINT32_MAX / 2 || own.size() > UINT32_MAX / 2) throw std::bad_alloc();
    const size_t freshHeader = folder.size() < kLargeHeader ? 4 : 12;
    const size_t freshNeeded = folder.size() + freshHeader + own.size() + 1;
    if (freshNeeded > UINT32_MAX / 2) throw std::bad_alloc();

    if (block_) {
        uint32_t commonAt = 0;
        bool hasCommon = folder.empty();
        if (!hasCommon) {
            if (const auto it = folders_.find(folder); it != folders_.end()) {
                commonAt = it->second;
                hasCommon = true;
            }
        }
        if (hasCommon && own.size() <= 128) {
            if (const auto w = whole_.find(wholeKey(0, commonAt, own)); w != whole_.end()) {
                block_->users.fetch_add(1, std::memory_order_relaxed);
                return Packed(block_->bytes() + w->second);
            }
        }
        const size_t folderBytes = hasCommon ? 0 : folder.size();
        const size_t futureCommonAt = hasCommon ? size_t(commonAt) : size_t(used_);
        const size_t selfAt = size_t(used_) + folderBytes;
        const size_t headerSize = (selfAt < kLargeHeader && futureCommonAt < kLargeHeader) ? 4 : 12;
        const size_t needed = folderBytes + headerSize + own.size() + 1;
        if (needed <= size_t(room_ - used_)) {
            if (!hasCommon) {
                commonAt = used_;
                std::memcpy(block_->bytes() + used_, folder.data(), folder.size());
                used_ += uint32_t(folder.size());
                folders_.try_emplace(std::move(folder), commonAt);
            }
            return writeEntry(commonAt, own);
        }
    }

    finish();
    room_ = std::max(size_, uint32_t(freshNeeded));
    block_ = Block::make(room_);
    uint32_t commonAt = 0;
    if (!folder.empty()) {
        std::memcpy(block_->bytes(), folder.data(), folder.size());
        used_ = uint32_t(folder.size());
        folders_.try_emplace(std::move(folder), 0u);
    }
    return writeEntry(commonAt, own);
}

Fields::Fields(const List& list) {
    std::string all;
    for (auto& [name, value] : list) for (const std::string* s : {&name, &value}) all.append(*s, 0, s->find('\0')) += '\0';
    *this = unpack(all);
}
Fields Fields::unpack(std::string_view packed) { return Packer(0).fields(packed); }

Fields::Iterator Fields::begin() const {
    if (empty()) return end();
    return {base(), own(), shared()};
}
Fields::Iterator Fields::end() const { return {}; }

Fields::Iterator& Fields::Iterator::operator++() {
    if (!next_ || *next_ == '\0') {
        at_ = nullptr;
        return *this;
    }
    at_ = next_;
    const bool common = *next_ == kCommon;
    if (common) ++next_;
    const char*& from = common ? shared_ : next_;
    const char* src = from;
    const bool indirect = *from == kRef;
    if (indirect) {
        src = base_ + read16(from + 1);
        from += 3;
    }
    const auto text = [&] { const std::string_view s(src); src += s.size() + 1; return s; };
    if (uint8_t(*src) >= 128) field_.first = kNames[size_t(uint8_t(*src++) - 128)];
    else {
        if (*src == kPlain) ++src;
        field_.first = text();
    }
    field_.second = text();
    if (!indirect) from = src;
    return *this;
}
bool Fields::operator==(const Fields& other) const {
    if (raw() == other.raw()) return true;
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
    if (empty()) return {};
    const char* o = own();
    if (*o != '/') return std::string(o);
    return std::string(shared()).append(o + 1);
}

} // namespace lv::core
