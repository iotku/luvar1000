#include "fields.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>
#include <unordered_map>

namespace lv::core {

struct Fields::Data {
    std::atomic<uint32_t> users;
    uint32_t size; // of the bytes, which follow
    char* bytes() { return reinterpret_cast<char*>(this + 1); }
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
constexpr char kPlain = 1; // before a name that could be taken for such a byte

void add(std::string& to, std::string_view name, std::string_view value) {
    static const auto* codes = [] {
        auto* all = new std::unordered_map<std::string_view, char>;
        for (size_t i = 0; i < std::size(kNames); ++i) all->emplace(kNames[i], char(128 + i));
        return all;
    }();
    name = name.substr(0, name.find('\0'));
    value = value.substr(0, value.find('\0'));
    if (const auto code = codes->find(name); code != codes->end()) to += code->second;
    else {
        if (name.empty() || uint8_t(name[0]) >= 128 || name[0] == kPlain) to += kPlain;
        to.append(name) += '\0';
    }
    to.append(value) += '\0';
}
} // namespace

Fields::Fields(const List::value_type* from, const List::value_type* to) {
    std::string all;
    for (; from != to; ++from) add(all, from->first, from->second);
    store(all);
}
Fields::Fields(const Fields& other) : data_(other.data_) { if (data_) data_->users.fetch_add(1, std::memory_order_relaxed); }
Fields::~Fields() {
    if (data_ && data_->users.fetch_sub(1, std::memory_order_acq_rel) == 1) std::free(data_);
}

void Fields::store(const std::string& all) {
    if (all.empty()) return;
    void* memory = std::malloc(sizeof(Data) + all.size());
    if (!memory) throw std::bad_alloc();
    data_ = new (memory) Data{{1}, uint32_t(all.size())};
    std::memcpy(data_->bytes(), all.data(), all.size());
}
std::string_view Fields::bytes() const { return data_ ? std::string_view(data_->bytes(), data_->size) : std::string_view(); }

Fields::Iterator& Fields::Iterator::operator++() {
    at_ = next_;
    if (at_ == end_) return *this;
    const auto text = [this] { const std::string_view s(next_); next_ += s.size() + 1; return s; };
    if (uint8_t(*next_) >= 128) field_.first = kNames[uint8_t(*next_++) - 128];
    else {
        if (*next_ == kPlain) ++next_;
        field_.first = text();
    }
    field_.second = text();
    return *this;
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
Fields Fields::unpack(std::string_view s) {
    std::string all;
    for (size_t at = 0; at < s.size();) {
        const size_t middle = s.find('\0', at), end = middle == s.npos ? s.npos : s.find('\0', middle + 1);
        if (end == s.npos) break;
        add(all, s.substr(at, middle - at), s.substr(middle + 1, end - middle - 1));
        at = end + 1;
    }
    Fields out;
    out.store(all);
    return out;
}

} // namespace lv::core
