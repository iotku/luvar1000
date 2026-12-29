#include "tag_file.h"
#include "core/text.h"

#include <taglib/aifffile.h>
#include <taglib/apefile.h>
#include <taglib/apetag.h>
#include <taglib/asffile.h>
#include <taglib/asfpicture.h>
#include <taglib/asftag.h>
#include <taglib/attachedpictureframe.h>
#include <taglib/fileref.h>
#include <taglib/flacfile.h>
#include <taglib/id3v1genres.h>
#include <taglib/id3v1tag.h>
#include <taglib/id3v2framefactory.h>
#include <taglib/id3v2header.h>
#include <taglib/id3v2tag.h>
#include <taglib/infotag.h>
#include <taglib/mp4file.h>
#if __has_include(<taglib/mp4itemfactory.h>)
#include <taglib/mp4itemfactory.h>
#define TAGLIB_FILLS_TABLES
#endif
#include <taglib/mpcfile.h>
#include <taglib/mpegfile.h>
#include <taglib/textidentificationframe.h>
#include <taglib/tpropertymap.h>
#include <taglib/trueaudiofile.h>
#include <taglib/unknownframe.h>
#include <taglib/vorbisfile.h>
#include <taglib/wavfile.h>
#include <taglib/wavpackfile.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace lv::library {
namespace {

namespace fs = std::filesystem;

// Our name, then TagLib's and others in use. A new field gets the first of them.
const std::map<std::string, std::vector<std::string>> kNames = {
    {"comment", {"COMMENT", "DESCRIPTION"}}, // some programs write the latter to FLAC and Ogg
    {"album artist", {"ALBUMARTIST", "ALBUM ARTIST", "ALBUM_ARTIST"}},
    {"totaltracks", {"TOTALTRACKS", "TRACKTOTAL"}},
    {"totaldiscs", {"TOTALDISCS", "DISCTOTAL"}},
    {"publisher", {"LABEL", "PUBLISHER"}},
    {"unsynced lyrics", {"LYRICS", "UNSYNCEDLYRICS", "UNSYNCED LYRICS"}},
    {"remixed by", {"REMIXER", "REMIXED BY", "MIXARTIST"}},
    {"encoded by", {"ENCODEDBY", "ENCODED BY", "ENCODED-BY"}},
    {"content group", {"CONTENTGROUP", "CONTENT GROUP", "GROUPING"}},
    {"original release date", {"ORIGINALDATE", "ORIGINAL RELEASE DATE"}},
    {"artistsortorder", {"ARTISTSORT", "ARTISTSORTORDER"}},
    {"albumsortorder", {"ALBUMSORT", "ALBUMSORTORDER"}},
    {"titlesortorder", {"TITLESORT", "TITLESORTORDER"}},
    {"albumartistsortorder", {"ALBUMARTISTSORT", "ALBUMARTISTSORTORDER"}}};

// TagLib fills some of its tables of names when they are first used, without a lock, so two threads
// doing that at once could crash. Call this before opening files.
void prepare() {
    static const bool done = [] {
        TagLib::PropertyMap title;
        title.insert("TITLE", TagLib::StringList("x"));
        TagLib::RIFF::Info::Tag().setProperties(title);
        TagLib::ASF::Tag().setProperties(title);
        TagLib::ID3v2::TextIdentificationFrame::involvedPeopleMap();
        // The roles of ID3v2.3, which reading such a tag turns into those of ID3v2.4
        TagLib::ID3v2::Tag old;
        old.header()->setMajorVersion(3);
        auto* people = new TagLib::ID3v2::TextIdentificationFrame("TIPL", TagLib::String::Latin1);
        TagLib::StringList pair("PRODUCER");
        pair.append("x");
        people->setText(pair);
        old.addFrame(people); // which owns it
        TagLib::ID3v2::FrameFactory::instance()->rebuildAggregateFrames(&old);
#ifdef TAGLIB_FILLS_TABLES
        const auto* factory = TagLib::MP4::ItemFactory::instance();
        factory->propertyKeyForName("\251nam");
        factory->nameForPropertyKey("TITLE");
        factory->itemFromProperty("TITLE", TagLib::StringList("x"));
#endif
        return true;
    }();
    (void)done;
}

TagLib::String str(const std::string& s) { return {core::encode(core::decode(s)), TagLib::String::UTF8}; }

std::string upperName(std::string s) {
    for (char& c : s) c = char(toupper(uint8_t(c)));
    return s;
}
std::vector<std::string> aliases(const std::string& name) {
    const auto k = kNames.find(name);
    return k == kNames.end() ? std::vector{upperName(name)} : k->second;
}
std::string ourName(const std::string& theirs) {
    for (auto& [ours, names] : kNames) if (std::find(names.begin(), names.end(), upperName(theirs)) != names.end()) return ours;
    return core::lower(theirs);
}

std::vector<std::string> get(const TagLib::PropertyMap& p, const std::string& name) {
    for (auto& a : aliases(name)) {
        const auto i = p.find(str(a));
        if (i == p.end()) continue;
        std::vector<std::string> out;
        for (auto& v : i->second) out.push_back(v.to8Bit(true));
        return out;
    }
    return {};
}
void set(TagLib::PropertyMap& p, const std::string& name, const std::vector<std::string>& values) {
    const auto names = aliases(name);
    std::string use = names[0];
    for (auto& a : names) if (p.contains(str(a))) { use = a; break; }
    for (auto& a : names) p.erase(str(a));
    TagLib::StringList list;
    for (auto& v : values) if (!v.empty()) list.append(str(v));
    if (!list.isEmpty()) p.replace(str(use), list);
}

// Formats with free names hold the total number of tracks by itself; others write "3/12".
bool separateTotals(TagLib::File* f) {
    return dynamic_cast<TagLib::Ogg::File*>(f) || dynamic_cast<TagLib::FLAC::File*>(f) || dynamic_cast<TagLib::APE::File*>(f)
        || dynamic_cast<TagLib::WavPack::File*>(f) || dynamic_cast<TagLib::MPC::File*>(f);
}

// TagLib misses the APE tags many TTA files have. FFmpeg reads them; nothing here can change them.
bool hiddenTags(TagLib::File* f, const std::string& path) {
    if (!dynamic_cast<TagLib::TrueAudio::File*>(f)) return false;
    std::ifstream in(path, std::ios::binary);
    for (const int end : {32, 160}) { // at the end, or before an ID3v1 tag
        char mark[8] = {};
        in.clear();
        if (in.seekg(-end, std::ios::end) && in.read(mark, 8) && !std::memcmp(mark, "APETAGEX", 8)) return true;
    }
    return false;
}

// Fields TagLib's properties leave out, though the file has them: in WMA all it does not know, and in
// MP4 the same before TagLib 2. These reach them by the names in the file.
constexpr const char kFreeForm[] = "----:com.apple.iTunes:";
struct Other { TagLib::String key; std::string name; };
std::vector<Other> others(TagLib::File* f) {
    std::vector<Other> out;
    const bool asf = dynamic_cast<TagLib::ASF::File*>(f), mp4 = dynamic_cast<TagLib::MP4::File*>(f);
    if (!asf && !mp4) return out;
    const TagLib::PropertyMap properties = f->properties();
    for (auto& key : properties.unsupportedData()) {
        std::string n = key.to8Bit(true);
        if (mp4) {
            if (n.rfind(kFreeForm, 0) != 0) continue; // such as the cover
            n.erase(0, sizeof kFreeForm - 1);
        } else if (n.find('/') != n.npos || n.rfind("Is", 0) == 0) continue; // about the file, not the music
        out.push_back({key, ourName(n)});
    }
    return out;
}
std::vector<std::string> otherValues(TagLib::File* f, const TagLib::String& key) {
    std::vector<std::string> out;
    if (auto* asf = dynamic_cast<TagLib::ASF::File*>(f)) {
        const auto list = asf->tag()->attribute(key);
        for (auto& v : list) out.push_back(v.toString().to8Bit(true));
    } else if (auto* mp4 = dynamic_cast<TagLib::MP4::File*>(f)) {
        const auto list = mp4->tag()->item(key).toStringList();
        for (auto& v : list) out.push_back(v.to8Bit(true));
    }
    return out;
}
// Replaces the field in this form; no values only removes it. False if the format has no such form.
bool setOther(TagLib::File* f, const std::string& name, const std::vector<std::string>& values) {
    auto* asf = dynamic_cast<TagLib::ASF::File*>(f);
    auto* mp4 = dynamic_cast<TagLib::MP4::File*>(f);
    if (!asf && !mp4) return false;
    for (auto& o : others(f)) if (o.name == name) asf ? asf->tag()->removeItem(o.key) : mp4->tag()->removeItem(o.key);
    TagLib::ASF::AttributeList attributes;
    TagLib::StringList strings;
    for (auto& v : values) if (!v.empty()) { attributes.append(TagLib::ASF::Attribute(str(v))); strings.append(str(v)); }
    if (strings.isEmpty()) return true;
    if (asf) asf->tag()->setAttribute(str(name), attributes);
    else mp4->tag()->setItem(str(kFreeForm + name), TagLib::MP4::Item(strings));
    return true;
}

#if TAGLIB_MAJOR_VERSION >= 2
using Offset = TagLib::offset_t;
using Length = size_t;
using Place = TagLib::offset_t;
#else
using Offset = long;
using Length = unsigned long;
using Place = unsigned long;
#endif

// A file for TagLib to change. TagLib's own does not tell when something could not be written, as on a full disk: the end of the
// sound would be missing, and all would seem well.
class Changed : public TagLib::IOStream {
    const std::string name_;
    const int fd_;
    off_t at_ = 0;
    int problem_ = 0; // the first one. Nothing is written after it

    void failed(int why) { if (!problem_) problem_ = why ? why : EIO; }
    size_t get(char* to, size_t size, off_t at) {
        size_t done = 0;
        while (done < size) {
            const ssize_t n = pread(fd_, to + done, size - done, at + off_t(done));
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) failed(errno);
            if (n <= 0) break;
            done += size_t(n);
        }
        return done;
    }
    void put(const char* from, size_t size, off_t at) {
        for (size_t done = 0; done < size && !problem_;) {
            const ssize_t n = pwrite(fd_, from + done, size - done, at + off_t(done));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return failed(n ? errno : EIO);
            done += size_t(n);
        }
    }
    void move(off_t from, off_t to) { // all from there on
        std::vector<char> part(1 << 20);
        const off_t end = length();
        const auto one = [&](off_t at, size_t n) { if (get(part.data(), n, at) != n) failed(EIO); else put(part.data(), n, to + (at - from)); };
        if (to < from) for (off_t at = from; at < end && !problem_; at += off_t(part.size())) one(at, size_t(std::min(off_t(part.size()), end - at)));
        else for (off_t left = end - from; left > 0 && !problem_;) { // from the end on, as it would run over itself
            const auto n = size_t(std::min(off_t(part.size()), left));
            one(from + (left -= off_t(n)), n);
        }
    }

public:
    explicit Changed(const std::string& name) : name_(name), fd_(open(name.c_str(), O_RDWR | O_CLOEXEC)) { if (fd_ < 0) throw std::system_error(errno, std::generic_category()); }
    ~Changed() override { close(fd_); }
    void check() const { if (problem_) throw std::system_error(problem_, std::generic_category()); }

    TagLib::FileName name() const override { return name_.c_str(); }
    bool readOnly() const override { return false; }
    bool isOpen() const override { return true; }
    TagLib::ByteVector readBlock(Length size) override {
        const off_t left = std::max(off_t(0), length() - at_);
        TagLib::ByteVector out(static_cast<unsigned>(std::min(size, Length(left))), 0);
        out.resize(static_cast<unsigned>(get(out.data(), out.size(), at_)));
        at_ += off_t(out.size());
        return out;
    }
    void writeBlock(const TagLib::ByteVector& data) override { put(data.data(), data.size(), at_); at_ += off_t(data.size()); }
    void insert(const TagLib::ByteVector& data, Place start = 0, Length replace = 0) override {
        const off_t end = length(), behind = std::min(end, off_t(start) + off_t(replace)), then = off_t(start) + off_t(data.size());
        if (behind < end && behind != then) move(behind, then);
        seek(Offset(start));
        writeBlock(data);
        if (then < behind) truncate(Offset(end - (behind - then)));
    }
    void removeBlock(Place start = 0, Length size = 0) override { insert(TagLib::ByteVector(), start, size); }
    void seek(Offset offset, Position from = Beginning) override { at_ = std::max(off_t(0), off_t(offset) + (from == Current ? at_ : from == End ? length() : 0)); }
    Offset tell() const override { return Offset(at_); }
    Offset length() override {
        struct stat s{};
        if (fstat(fd_, &s)) failed(errno);
        return Offset(s.st_size);
    }
    void truncate(Offset size) override { if (!problem_ && ftruncate(fd_, off_t(size))) failed(errno); }
};

struct Pair { const char *number, *total; };
constexpr Pair kPairs[] = {{"tracknumber", "totaltracks"}, {"discnumber", "totaldiscs"}};

// MP3

using Mp3 = TagLib::MPEG::File;
static_assert(unsigned(Mp3::ID3v1) == kId3v1 && unsigned(Mp3::ID3v2) == kId3v2 && unsigned(Mp3::APE) == kApe);
std::atomic<Mp3Tags> newTags{Mp3Tags{kId3v2 | kId3v1, 4}};

Mp3Tags tagsOf(Mp3& f) { // that are in the file
    Mp3Tags t{(f.hasID3v1Tag() ? kId3v1 : 0u) | (f.hasID3v2Tag() ? kId3v2 : 0u) | (f.hasAPETag() ? kApe : 0u), newTags.load().version};
    if (t.kinds & kId3v2) t.version = f.ID3v2Tag()->header()->majorVersion() < 4 ? 3 : 4;
    return t;
}

// A text that came with ID3v2.4, though many programs write it to ID3v2.3, too. TagLib would leave it
// out there, so it learns the name only when that is written.
class LaterText : public TagLib::ID3v2::TextIdentificationFrame {
    const TagLib::ByteVector name_;

public:
    LaterText(const TagLib::ByteVector& name, const TagLib::StringList& text) : TextIdentificationFrame("XLVR", TagLib::String::UTF16), name_(name) { setText(text); }

protected:
    TagLib::ByteVector renderFields() const override { header()->setFrameID(name_); return TextIdentificationFrame::renderFields(); }
};

bool write(Mp3& f, Mp3Tags t) { return f.save(int(t.kinds), Mp3::StripOthers, t.version == 3 ? TagLib::ID3v2::v3 : TagLib::ID3v2::v4, Mp3::DoNotDuplicate); }

bool sameFields(const TagLib::PropertyMap& a, const TagLib::PropertyMap& b) { // whatever else is there, unlike ==
    if (a.size() != b.size()) return false;
    for (auto& [key, values] : a) if (const auto i = b.find(key); i == b.end() || i->second != values) return false;
    return true;
}

// Frames of ID3v2.3 that TagLib leaves out when it reads a file, as ID3v2.4 has none like them: an older kind of volume and
// equaliser settings, dates of recording and the size. For addFrame()
std::vector<TagLib::ByteVector> olderFrames(Changed& f) {
    std::vector<TagLib::ByteVector> out;
    f.seek(0);
    const TagLib::ByteVector head = f.readBlock(10);
    if (head.size() < 10 || !head.startsWith("ID3") || head[3] != 3 || head[5]) return out; // with flags the frames look different, and few programs set them
    unsigned size = 0;
    for (unsigned i = 6; i < 10; ++i) size = size << 7 | (head[int(i)] & 0x7F);
    const TagLib::ByteVector all = f.readBlock(size);
    for (unsigned at = 0; at + 10 <= all.size() && all[int(at)];) {
        const TagLib::ByteVector name = all.mid(at, 4);
        const unsigned n = all.toUInt(at + 4);
        if (n > all.size() - at - 10) break;
        const bool plain = !all[int(at) + 8] && !all[int(at) + 9];
        for (const char* left : {"RVAD", "EQUA", "TRDA", "TSIZ"})
            if (plain && n && name == left) {
                TagLib::ByteVector now = name; // the size is written as ID3v2.4 has it, as an UnknownFrame expects
                for (int i = 21; i >= 0; i -= 7) now.append(char(n >> i & 0x7F));
                out.push_back(now.append(TagLib::ByteVector(2, 0)).append(all.mid(at + 10, n)));
            }
        at += 10 + n;
    }
    return out;
}

// ID3v2.3 cannot hold everything. What would be lost makes it ID3v2.4, or an error if it must not.
void save(TagLib::FileRef& ref, Changed& stream, const std::string& shown, Mp3Tags t, bool must) {
    Mp3& f = *dynamic_cast<Mp3*>(ref.file());
    const auto failed = [&] { return Error("cannot write tags to " + shown); };
    if (!(t.kinds & kId3v2) || t.version != 3) { if (!write(f, t)) throw failed(); return; }
    auto* tag = f.ID3v2Tag(true);
    const TagLib::PropertyMap all = tag->properties();
    bool fits = true;
    for (const char* name : {"ASPI", "EQU2", "RVA2", "SEEK", "SIGN"}) fits &= tag->frameList(name).isEmpty();
    if (fits) {
        for (const char* name : {"TDRL", "TDTG", "TMOO", "TPRO", "TSOA", "TSOP", "TSOT", "TSST"}) {
            std::vector<TagLib::StringList> texts;
            const auto frames = tag->frameList(name);
            for (auto* frame : frames) if (auto* x = dynamic_cast<TagLib::ID3v2::TextIdentificationFrame*>(frame)) texts.push_back(x->fieldList());
            if (!texts.empty()) tag->removeFrames(name);
            for (auto& text : texts) tag->addFrame(new LaterText(name, text)); // which owns it
        }
        for (auto& frame : olderFrames(stream)) tag->addFrame(new TagLib::ID3v2::UnknownFrame(frame));
        if (!write(f, t)) throw failed();
        stream.check();
        ref = TagLib::FileRef(&stream, false);
        Mp3* again = dynamic_cast<Mp3*>(ref.file());
        if (!again) throw failed();
        if (sameFields(again->ID3v2Tag(true)->properties(), all)) return;
        if (!must) { // another try, with all of it
            again->ID3v2Tag()->setProperties(all);
            t.version = 4;
            if (!write(*again, t)) throw failed();
            return;
        }
    }
    if (must) throw Error("ID3v2.3 cannot hold all tags of " + shown);
    t.version = 4;
    if (!write(f, t)) throw failed();
}

// If ID3v1 has room for all of it
bool fitsOldest(const TagLib::PropertyMap& p) {
    for (auto& [key, values] : p) {
        if (values.size() != 1) return false;
        const TagLib::String v = values.front();
        const std::string name = key.to8Bit(true);
        if (name == "TRACKNUMBER") { bool number = false; const int n = v.toInt(&number); if (!number || n < 1 || n > 255) return false; }
        else if (name == "GENRE") { if (TagLib::ID3v1::genreIndex(v) == 255) return false; }
        else if (const size_t room = name == "TITLE" || name == "ARTIST" || name == "ALBUM" ? 30 : name == "COMMENT" ? 28 : name == "DATE" ? 4 : 0; !v.isLatin1() || v.size() > room) return false;
    }
    return true;
}

std::string firstOf(const std::vector<std::string>& v) { return v.empty() ? "" : v[0]; }

// fresh: the file is new, and what tags it has are those of the program that made it
void edit(const std::string& file, const std::string& shown, TagChanges changes, bool fresh) {
    prepare();
    Changed stream(file);
    TagLib::FileRef ref(&stream, false);
    if (ref.isNull()) throw Error("cannot write tags to this kind of file: " + shown);
    if (hiddenTags(ref.file(), file)) throw Error("cannot change APE tags in a TTA file: " + shown);
    if (dynamic_cast<TagLib::ASF::File*>(ref.file()))
        for (const char* name : {"title", "artist", "copyright", "comment"}) { // WMA has room for one value
            const auto c = changes.find(name);
            if (c == changes.end()) continue;
            std::string all;
            for (auto& v : c->second) if (!v.empty()) all += (all.empty() ? "" : "; ") + v;
            c->second = {all};
        }
    TagLib::PropertyMap p = ref.file()->properties();
    for (auto& [name, values] : changes)
        if (std::none_of(std::begin(kPairs), std::end(kPairs), [&, &n = name](auto& pair) { return n == pair.number || n == pair.total; })) set(p, name, values);
    for (auto& pair : kPairs) {
        const auto number = changes.find(pair.number), total = changes.find(pair.total);
        if (number == changes.end() && total == changes.end()) continue;
        std::string n = firstOf(get(p, pair.number)), t = firstOf(get(p, pair.total));
        const auto split = [&] {
            const size_t slash = n.find('/');
            if (slash == n.npos) return;
            t = n.substr(slash + 1);
            n.erase(slash);
        };
        split();
        if (number != changes.end()) { n = firstOf(number->second); split(); }
        if (total != changes.end()) t = firstOf(total->second);
        if (!separateTotals(ref.file()) && !t.empty()) { n = (n.empty() ? "0" : n) + "/" + t; t.clear(); }
        set(p, pair.number, {n});
        set(p, pair.total, {t});
    }
    auto* mp3 = dynamic_cast<Mp3*>(ref.file());
    Mp3Tags kept;
    TagLib::PropertyMap refused;
    if (mp3) {
        kept = tagsOf(*mp3);
        if (fresh || !kept.kinds) kept = newTags;
        if (kept.kinds == kId3v1 && !fitsOldest(p)) kept.kinds |= kId3v2;
        if (kept.kinds & kId3v2) refused = mp3->ID3v2Tag(true)->setProperties(p);
        if (kept.kinds & kId3v1) mp3->ID3v1Tag(true)->setProperties(p);
        if ((kept.kinds & kApe) && !(kept.kinds & kId3v2)) refused = mp3->APETag(true)->setProperties(p);
        else if (kept.kinds & kApe) { // may hold only a few, such as the gain, and others than ID3v2 has. Those that it shares change
            TagLib::PropertyMap q = mp3->APETag(true)->properties();
            auto also = changes;
            for (auto& pair : kPairs) if (also.count(pair.number) || also.count(pair.total)) also[pair.number], also[pair.total];
            for (auto& [name, values] : also) if (!get(q, name).empty()) set(q, name, get(p, name));
            mp3->APETag()->setProperties(q);
        }
    } else refused = ref.file()->setProperties(p);
    for (auto& [name, values] : changes) {
        const auto names = aliases(name);
        const bool other = std::any_of(names.begin(), names.end(), [&](auto& a) { return refused.contains(str(a)); });
        if (!setOther(ref.file(), name, other ? values : std::vector<std::string>{}) && other) throw Error("this kind of file cannot hold \"" + name + "\": " + shown);
    }
    if (mp3) save(ref, stream, shown, kept, false);
    else if (!ref.save()) throw Error("cannot write tags to " + shown);
    stream.check();
}

} // namespace

std::optional<Tags> readTags(const std::string& path) {
    prepare();
    const TagLib::FileRef ref(path.c_str(), false);
    if (ref.isNull() || hiddenTags(ref.file(), path)) return std::nullopt;
    Tags out;
    std::map<std::string, std::string> from; // aliases of one field may both be there
    for (auto& [key, values] : ref.file()->properties()) {
        const std::string name = ourName(key.to8Bit(true)), theirs = key.to8Bit(true);
        if (!from.emplace(name, theirs).second) continue;
        for (auto& v : values) {
            std::pair tag{name, v.to8Bit(true)};
            // MP3 files often hold the same comment twice, in two forms.
            if (!v.isEmpty() && (name != "comment" || std::find(out.begin(), out.end(), tag) == out.end())) out.push_back(std::move(tag));
        }
    }
    for (auto& o : others(ref.file()))
        for (auto& v : otherValues(ref.file(), o.key)) if (!v.empty()) out.emplace_back(o.name, std::move(v));
    std::erase_if(out, [](auto& t) { return t.first.rfind("itun", 0) == 0; }); // encoder data, not for people
    for (auto& pair : kPairs) {
        const auto n = std::find_if(out.begin(), out.end(), [&](auto& t) { return t.first == pair.number; });
        if (n == out.end()) continue;
        const size_t slash = n->second.find('/');
        if (slash == n->second.npos) continue;
        const std::string total = n->second.substr(slash + 1);
        n->second.erase(slash);
        if (n->second.empty() || n->second == "0") out.erase(n);
        if (!total.empty() && !from.count(pair.total)) out.emplace_back(pair.total, total);
    }
    return out;
}

namespace {

struct Descriptor {
    explicit Descriptor(int f) : fd(f) {}
    Descriptor(const Descriptor&) = delete;
    ~Descriptor() { if (fd >= 0) close(fd); }
    const int fd;
};

// As much as there is, up to size
size_t readAt(int fd, char* to, size_t size, off_t at) {
    size_t done = 0;
    while (done < size) {
        const ssize_t n = pread(fd, to + done, size - done, at + off_t(done));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) throw std::system_error(errno, std::generic_category());
        if (!n) break;
        done += size_t(n);
    }
    return done;
}

// Whether nobody else has the file open. Who opens it while the descriptor is open waits.
bool alone(int fd) {
    return !fcntl(fd, F_SETSIG, SIGURG) && !fcntl(fd, F_SETLEASE, F_WRLCK); // of that signal programs take no notice, while the usual one ends them
}

// Makes the file the same as the copy, by writing only what differs. It so keeps the date of its creation and all else that
// belongs to it. False: it is as it was, and the copy has to take its place. That is so while somebody reads it and the sound
// would move under them. Once it is being written, begun is set.
bool update(const std::string& real, const std::string& copy, bool always, bool& begun) {
    const Descriptor from(open(copy.c_str(), O_RDONLY | O_CLOEXEC)), to(open(real.c_str(), O_RDWR | O_CLOEXEC));
    struct stat a{}, b{};
    if (from.fd < 0 || to.fd < 0 || fstat(from.fd, &a) || fstat(to.fd, &b)) return false;
    if (a.st_size != b.st_size && !alone(to.fd) && !always) return false;
    if (a.st_size > b.st_size && fallocate(to.fd, FALLOC_FL_KEEP_SIZE, b.st_size, a.st_size - b.st_size) && errno != EOPNOTSUPP && errno != ENOSYS)
        throw std::system_error(errno, std::generic_category()); // while nothing has happened
    std::vector<char> want(1 << 20), have(want.size());
    constexpr size_t kPart = 4096;
    for (off_t at = 0; at < a.st_size;) {
        const size_t n = readAt(from.fd, want.data(), want.size(), at), m = readAt(to.fd, have.data(), have.size(), at);
        if (!n) throw std::system_error(EIO, std::generic_category());
        for (size_t i = 0; i < n; i += kPart) {
            const size_t size = std::min(kPart, n - i);
            if (i + size <= m && !std::memcmp(&want[i], &have[i], size)) continue;
            begun = true;
            for (size_t done = 0; done < size;) {
                const ssize_t w = pwrite(to.fd, &want[i + done], size - done, at + off_t(i + done));
                if (w < 0 && errno == EINTR) continue;
                if (w <= 0) throw std::system_error(w ? errno : EIO, std::generic_category());
                done += size_t(w);
            }
        }
        at += off_t(n);
    }
    if (a.st_size < b.st_size) {
        begun = true;
        if (ftruncate(to.fd, a.st_size)) throw std::system_error(errno, std::generic_category());
    }
    if (begun && fsync(to.fd)) throw std::system_error(errno, std::generic_category());
    return true;
}

} // namespace

// Changes a copy first, so that nothing happens to the file if that fails. While the file itself is written the copy is whole.
static void replace(const std::string& path, const std::function<void(const std::string& file)>& change) {
    std::error_code error;
    const std::string real = fs::canonical(path, error); // through links
    struct stat s{};
    if (error || stat(real.c_str(), &s)) throw Error("cannot open " + path);
    if (!S_ISREG(s.st_mode)) throw Error("not a file: " + path);
    if (access(real.c_str(), W_OK)) throw Error("cannot write to " + path + ": " + std::strerror(errno));

    const fs::path p(real);
    const std::string name = p.filename(), end = name.size() <= 100 ? "-" + name : p.extension().string(); // says whose copy it is
    std::string copy = (p.parent_path() / (".tagging-XXXXXX" + end)).string();
    const int made = mkstemps(copy.data(), int(end.size()));
    if (made < 0) throw Error("cannot write beside " + path + ": " + std::strerror(errno));
    close(made);
    bool begun = false;
    try {
        fs::copy_file(real, copy, fs::copy_options::overwrite_existing, error);
        if (error) throw Error("cannot copy " + path + ": " + error.message());
        change(copy);
        if (chown(copy.c_str(), s.st_uid, s.st_gid)) {} // only possible, and needed, for root
        const int fd = open(copy.c_str(), O_RDONLY | O_CLOEXEC);
        const bool stored = fd >= 0 && fchmod(fd, s.st_mode & 07777) == 0 && fsync(fd) == 0;
        if (fd >= 0) close(fd);
        if (!stored) throw Error("cannot write beside " + path + ": " + std::strerror(errno));
        { // Its name has to be on the disk as well, before the file is touched. Some network drives cannot do this
            const Descriptor folder(open(p.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
            if (folder.fd >= 0) fsync(folder.fd);
        }
        if (update(real, copy, s.st_nlink > 1, begun)) unlink(copy.c_str()); // another file would be parted from its other names
        else if (rename(copy.c_str(), real.c_str())) throw Error("cannot replace " + path + ": " + std::strerror(errno));
    } catch (const std::system_error& e) {
        if (begun) throw Error("cannot write all of " + path + ": " + e.code().message() + ". The whole file is in " + copy);
        unlink(copy.c_str());
        throw Error("cannot write to " + path + ": " + e.code().message());
    } catch (...) {
        unlink(copy.c_str());
        throw;
    }
}

TagChanges difference(const Tags& from, const Tags& to) {
    TagChanges was, changes;
    for (auto& [name, value] : from) was[name].push_back(value);
    for (auto& [name, value] : to) changes[name].push_back(value);
    for (auto& [name, values] : was)
        if (const auto [at, gone] = changes.try_emplace(name); !gone && at->second == values) changes.erase(at);
    return changes;
}

void writeTags(const std::string& path, const TagChanges& changes, bool direct) {
    for (auto& [name, values] : changes)
        if (name.empty() || core::lower(name) != name) throw Error("not a field name: \"" + name + "\"");
    if (direct) edit(path, path, changes, true);
    else replace(path, [&](const std::string& file) { edit(file, path, changes, false); });
}

namespace {

using Picture = TagLib::FLAC::Picture; // also ID3v2's kinds of picture, by the same numbers

TagLib::ID3v2::Tag* id3(TagLib::File* f) {
    if (auto* x = dynamic_cast<Mp3*>(f)) return x->ID3v2Tag(true);
    if (auto* x = dynamic_cast<TagLib::RIFF::WAV::File*>(f)) return x->ID3v2Tag();
    if (auto* x = dynamic_cast<TagLib::RIFF::AIFF::File*>(f)) return x->tag();
    return nullptr;
}
TagLib::APE::Tag* ape(TagLib::File* f, bool create) {
    if (auto* x = dynamic_cast<TagLib::WavPack::File*>(f)) return x->APETag(create);
    if (auto* x = dynamic_cast<TagLib::APE::File*>(f)) return x->APETag(create);
    if (auto* x = dynamic_cast<TagLib::MPC::File*>(f)) return x->APETag(create);
    if (auto* x = dynamic_cast<Mp3*>(f)) return x->APETag(create);
    return nullptr;
}
TagLib::Ogg::XiphComment* xiph(TagLib::File* f) {
    return dynamic_cast<TagLib::Ogg::File*>(f) ? dynamic_cast<TagLib::Ogg::XiphComment*>(f->tag()) : nullptr;
}

std::string mimeOf(const TagLib::ByteVector& d) {
    return d.startsWith("\x89PNG") ? "image/png" : d.startsWith("GIF8") ? "image/gif" : d.startsWith("BM") ? "image/bmp" : d.startsWith("RIFF") && d.containsAt("WEBP", 8) ? "image/webp" : "image/jpeg";
}
std::unique_ptr<Picture> picture(const TagLib::ByteVector& data, int type, const TagLib::String& description, const std::string& mime = "") {
    auto p = std::make_unique<Picture>();
    p->setData(data);
    p->setType(Picture::Type(type));
    p->setDescription(description);
    p->setMimeType(str(mime.find('/') == mime.npos ? mimeOf(data) : mime));
    return p;
}

constexpr const char* kAsfPicture = "WM/Picture";
constexpr const char* kApePictures[] = {"COVER ART (FRONT)", "COVER ART (BACK)"};

std::vector<std::unique_ptr<Picture>> pictures(TagLib::File* f) {
    std::vector<std::unique_ptr<Picture>> out;
    TagLib::List<Picture*> list;
    if (auto* x = dynamic_cast<TagLib::FLAC::File*>(f)) list = x->pictureList();
    else if (auto* c = xiph(f)) list = c->pictureList();
    for (auto* p : list) out.push_back(picture(p->data(), p->type(), p->description(), p->mimeType().to8Bit(true)));
    if (auto* t = id3(f)) {
        const auto frames = t->frameList("APIC");
        for (auto* frame : frames)
            if (auto* p = dynamic_cast<TagLib::ID3v2::AttachedPictureFrame*>(frame)) out.push_back(picture(p->picture(), int(p->type()), p->description(), p->mimeType().to8Bit(true)));
    }
    if (auto* x = dynamic_cast<TagLib::MP4::File*>(f)) {
        const auto covers = x->tag()->item("covr").toCoverArtList();
        for (auto& c : covers) out.push_back(picture(c.data(), Picture::FrontCover, {}));
    }
    if (auto* x = dynamic_cast<TagLib::ASF::File*>(f)) {
        const auto list = x->tag()->attribute(kAsfPicture);
        for (auto& a : list) if (const auto p = a.toPicture(); p.isValid()) out.push_back(picture(p.picture(), int(p.type()), p.description(), p.mimeType().to8Bit(true)));
    }
    if (auto* t = out.empty() ? ape(f, false) : nullptr)
        for (const char* key : kApePictures) {
            const auto item = t->itemListMap().find(key);
            if (item == t->itemListMap().end()) continue;
            const TagLib::ByteVector data = item->second.binaryData(); // a file name, a zero, the picture
            const int zero = data.find('\0');
            if (zero >= 0) out.push_back(picture(data.mid(unsigned(zero) + 1), key[11] == 'F' ? Picture::FrontCover : Picture::BackCover, {}));
        }
    return out;
}

void add(TagLib::ID3v2::Tag& t, const Picture& p) {
    auto* frame = new TagLib::ID3v2::AttachedPictureFrame;
    frame->setPicture(p.data());
    frame->setType(TagLib::ID3v2::AttachedPictureFrame::Type(p.type()));
    frame->setDescription(p.description());
    frame->setMimeType(p.mimeType());
    t.addFrame(frame); // takes it over
}
void add(TagLib::APE::Tag& t, const Picture& p, bool only) {
    const bool back = p.type() == Picture::BackCover;
    if (p.type() != Picture::FrontCover && !back && !only) return; // no agreed name
    TagLib::ByteVector data(p.mimeType() == "image/png" ? "cover.png" : "cover.jpg");
    data.append('\0');
    data.append(p.data());
    t.setData(back ? "Cover Art (Back)" : "Cover Art (Front)", data);
}

TagLib::MP4::CoverArt mp4Cover(const Picture& p) {
    using Art = TagLib::MP4::CoverArt;
    const std::string mime = p.mimeType().to8Bit(true);
    return Art(mime == "image/png" ? Art::PNG : mime == "image/gif" ? Art::GIF : mime == "image/bmp" ? Art::BMP : Art::JPEG, p.data());
}
void add(TagLib::ASF::AttributeList& list, const Picture& p) {
    TagLib::ASF::Picture a;
    a.setPicture(p.data());
    a.setType(TagLib::ASF::Picture::Type(p.type()));
    a.setDescription(p.description());
    a.setMimeType(p.mimeType());
    list.append(TagLib::ASF::Attribute(a));
}

void setPictures(const std::string& file, const std::string& shown, const std::vector<PictureData>& all) {
    prepare();
    Changed stream(file);
    TagLib::FileRef ref(&stream, false);
    if (ref.isNull()) throw Error("cannot write pictures to this kind of file: " + shown);
    TagLib::File* f = ref.file();
    if (hiddenTags(f, file)) throw Error("cannot change APE tags in a TTA file: " + shown);
    std::vector<std::unique_ptr<Picture>> list;
    for (auto& p : all) {
        if (p.bytes.size() > 16'000'000) throw Error("a picture of more than 16 MB does not fit into tags: " + shown); // of FLAC, so nowhere
        list.push_back(picture({p.bytes.data(), unsigned(p.bytes.size())}, p.type, str(p.description), p.mime));
    }
    const auto count = [&](auto what) { return std::count_if(all.begin(), all.end(), what); };
    if (auto* x = dynamic_cast<TagLib::FLAC::File*>(f)) {
        x->removePictures();
        for (auto& p : list) x->addPicture(p.release()); // which owns it
    } else if (auto* c = xiph(f)) {
        c->removeAllPictures();
        for (auto& p : list) c->addPicture(p.release());
    } else if (auto* m = dynamic_cast<TagLib::MP4::File*>(f)) {
        if (count([](auto& p) { return p.front(); }) != std::ssize(all)) throw Error("MP4 files hold only front covers: " + shown);
        TagLib::MP4::CoverArtList covers;
        for (auto& p : list) covers.append(mp4Cover(*p));
        if (list.empty()) m->tag()->removeItem("covr");
        else m->tag()->setItem("covr", covers);
    } else if (auto* w = dynamic_cast<TagLib::ASF::File*>(f)) {
        TagLib::ASF::AttributeList attributes;
        for (auto& p : list) add(attributes, *p);
        w->tag()->removeItem(kAsfPicture);
        if (!list.empty()) w->tag()->setAttribute(kAsfPicture, attributes);
    } else {
        auto* mp3 = dynamic_cast<Mp3*>(f);
        Mp3Tags kept = mp3 ? tagsOf(*mp3) : Mp3Tags{};
        if (mp3 && list.empty() && !kept.kinds) return;
        if (!kept.kinds) kept = newTags;
        if (mp3 && !list.empty() && !(kept.kinds & (kId3v2 | kApe))) kept.kinds |= kId3v2; // ID3v1 has no room
        const bool two = !mp3 || (kept.kinds & kId3v2);
        const auto* wav = dynamic_cast<TagLib::RIFF::WAV::File*>(f);
        const bool fresh = mp3 ? !mp3->hasID3v2Tag() : wav && !wav->hasID3v2Tag();
        const TagLib::PropertyMap texts = f->properties();
        auto* t = two ? id3(f) : nullptr;
        auto* a = !mp3 || (kept.kinds & kApe) ? ape(f, !t && !list.empty()) : nullptr;
        if (!t && !a) {
            if (list.empty()) return;
            throw Error("this kind of file cannot hold pictures: " + shown);
        }
        if (a) for (const char* key : kApePictures) a->removeItem(key);
        if (t) {
            if (fresh && !list.empty()) t->setProperties(texts); // as it comes before the older tags, which would be hidden
            t->removeFrames("APIC");
            for (auto& p : list) add(*t, *p);
        } else {
            const auto fronts = count([](auto& p) { return p.front(); }), backs = count([](auto& p) { return p.type == kBack; });
            if (fronts > 1 || backs > 1 || fronts + backs != std::ssize(all)) throw Error("APE tags hold only a front and a back cover: " + shown);
            for (auto& p : list) add(*a, *p, false);
        }
        if (mp3) {
            save(ref, stream, shown, kept, false);
            return stream.check();
        }
    }
    if (!ref.save()) throw Error("cannot write pictures to " + shown);
    stream.check();
}

} // namespace

bool sameType(int a, int b) {
    const auto artist = [](int t) { return t >= 7 && t <= 10; };
    return a == b || (artist(a) && artist(b));
}
bool samePictures(const std::vector<PictureData>& a, const std::vector<PictureData>& b) {
    return std::is_permutation(a.begin(), a.end(), b.begin(), b.end());
}
std::vector<PictureData> changed(std::vector<PictureData> all, const std::vector<PictureChange>& changes) {
    for (auto& c : changes) {
        size_t at = all.size(); // it keeps the place of the one before
        for (size_t i = all.size(); i--;) if (c.type < 0 || sameType(all[i].type, c.type)) { all.erase(all.begin() + ptrdiff_t(i)); at = i; }
        if (c.bytes && c.type >= 0) all.insert(all.begin() + ptrdiff_t(std::min(at, all.size())), PictureData{*c.bytes, c.type, "", ""});
    }
    return all;
}

void writePictures(const std::string& path, const std::vector<PictureData>& all) {
    replace(path, [&](const std::string& file) { setPictures(file, path, all); });
}

std::vector<PictureData> readPictures(const std::string& path) {
    prepare();
    std::vector<PictureData> out;
    const TagLib::FileRef ref(path.c_str(), false);
    if (!ref.isNull())
        for (auto& p : pictures(ref.file())) out.push_back({std::string(p->data().data(), p->data().size()), int(p->type()), p->description().to8Bit(true), p->mimeType().to8Bit(true)});
    return out;
}

void copyPictures(const std::string& from, const std::string& to) {
    prepare();
    const TagLib::FileRef in(from.c_str(), false);
    if (in.isNull()) return;
    const auto all = pictures(in.file());
    if (all.empty()) return;
    Changed stream(to);
    TagLib::FileRef out(&stream, false);
    if (out.isNull()) throw Error("cannot write to " + to);
    TagLib::File* f = out.file();
    auto* mp3 = dynamic_cast<Mp3*>(f);
    Mp3Tags kept = mp3 ? tagsOf(*mp3) : Mp3Tags{};
    if (!kept.kinds) kept = newTags;
    TagLib::MP4::CoverArtList covers;
    for (auto& p : all) {
        if (auto* x = dynamic_cast<TagLib::FLAC::File*>(f)) x->addPicture(new Picture(p->render())); // takes it over
        else if (auto* c = xiph(f)) c->addPicture(new Picture(p->render()));
        else if (auto* t = mp3 && !(kept.kinds & kId3v2) ? nullptr : id3(f)) add(*t, *p);
        else if (dynamic_cast<TagLib::MP4::File*>(f)) covers.append(mp4Cover(*p));
        else if (auto* a = mp3 && !(kept.kinds & kApe) ? nullptr : ape(f, true)) add(*a, *p, all.size() == 1);
    }
    if (auto* x = dynamic_cast<TagLib::MP4::File*>(f)) x->tag()->setItem("covr", covers);
    if (mp3) save(out, stream, to, kept, false);
    else if (!out.save()) throw Error("cannot write to " + to);
    stream.check();
}

void setNewTags(Mp3Tags style) { newTags = style; }

Mp3Tags mp3Tags(const std::string& path) {
    prepare();
    Mp3 f(path.c_str(), false);
    if (!f.isValid()) throw Error("not an MP3 file: " + path);
    return tagsOf(f);
}

void setMp3Tags(const std::string& path, Mp3Tags want) {
    if (!want.kinds) throw Error("no kind of tag was chosen");
    prepare();
    replace(path, [&](const std::string& file) {
        Changed stream(file);
        TagLib::FileRef ref(&stream, false);
        auto* f = dynamic_cast<Mp3*>(ref.file());
        if (!f) throw Error("not an MP3 file: " + path);
        const Mp3Tags had = tagsOf(*f);
        if (!had.kinds) return; // nothing to put there
        // Each form may hold what the others do not
        TagLib::PropertyMap all;
        std::vector<TagLib::PropertyMap> from;
        if (had.kinds & kId3v2) from.push_back(f->ID3v2Tag()->properties());
        if (had.kinds & kApe) from.push_back(f->APETag()->properties());
        if (had.kinds & kId3v1) from.push_back(f->ID3v1Tag()->properties());
        for (auto& p : from) {
            std::vector<std::pair<TagLib::String, TagLib::StringList>> more;
            for (auto& [key, values] : p) if (get(all, ourName(key.to8Bit(true))).empty()) more.emplace_back(key, values);
            for (auto& [key, values] : more) all.insert(key, values);
        }
        const auto shown = pictures(f);
        if (want.kinds & kId3v2) {
            f->ID3v2Tag(true)->setProperties(all);
            if (f->ID3v2Tag()->frameList("APIC").isEmpty()) for (auto& p : shown) add(*f->ID3v2Tag(), *p);
        }
        if (want.kinds & kApe) {
            f->APETag(true)->setProperties(all);
            if (!(had.kinds & kApe)) for (auto& p : shown) add(*f->APETag(), *p, shown.size() == 1);
        }
        if (want.kinds & kId3v1) f->ID3v1Tag(true)->setProperties(all);
        save(ref, stream, path, want, true);
        stream.check();
    });
}

} // namespace lv::library
