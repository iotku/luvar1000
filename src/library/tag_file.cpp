#include "tag_file.h"
#include "core/text.h"

#include <taglib/aifffile.h>
#include <taglib/apefile.h>
#include <taglib/apetag.h>
#include <taglib/asffile.h>
#include <taglib/asftag.h>
#include <taglib/attachedpictureframe.h>
#include <taglib/fileref.h>
#include <taglib/flacfile.h>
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
#include <taglib/vorbisfile.h>
#include <taglib/wavfile.h>
#include <taglib/wavpackfile.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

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

struct Pair { const char *number, *total; };
constexpr Pair kPairs[] = {{"tracknumber", "totaltracks"}, {"discnumber", "totaldiscs"}};

std::string firstOf(const std::vector<std::string>& v) { return v.empty() ? "" : v[0]; }

void edit(const std::string& file, const std::string& shown, TagChanges changes) {
    prepare();
    TagLib::FileRef ref(file.c_str(), false);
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
    const TagLib::PropertyMap refused = ref.file()->setProperties(p);
    for (auto& [name, values] : changes) {
        const auto names = aliases(name);
        const bool other = std::any_of(names.begin(), names.end(), [&](auto& a) { return refused.contains(str(a)); });
        if (!setOther(ref.file(), name, other ? values : std::vector<std::string>{}) && other) throw Error("this kind of file cannot hold \"" + name + "\": " + shown);
    }
    if (!ref.save()) throw Error("cannot write tags to " + shown);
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

void writeTags(const std::string& path, const TagChanges& changes, bool direct) {
    for (auto& [name, values] : changes)
        if (name.empty() || core::lower(name) != name) throw Error("not a field name: \"" + name + "\"");
    if (direct) { edit(path, path, changes); return; }
    std::error_code error;
    const std::string real = fs::canonical(path, error); // through links
    struct stat s{};
    if (error || stat(real.c_str(), &s)) throw Error("cannot open " + path);
    if (!S_ISREG(s.st_mode)) throw Error("not a file: " + path);
    if (access(real.c_str(), W_OK)) throw Error("cannot write to " + path + ": " + std::strerror(errno));
    if (s.st_nlink > 1) { edit(real, path, changes); return; } // a copy would part it from its other names

    const fs::path p(real);
    const std::string extension = p.extension();
    std::string copy = (p.parent_path() / (".tagging-XXXXXX" + extension)).string();
    const int made = mkstemps(copy.data(), int(extension.size()));
    if (made < 0) throw Error("cannot write beside " + path + ": " + std::strerror(errno));
    close(made);
    try {
        fs::copy_file(real, copy, fs::copy_options::overwrite_existing, error);
        if (error) throw Error("cannot copy " + path + ": " + error.message());
        edit(copy, path, changes);
        if (chown(copy.c_str(), s.st_uid, s.st_gid)) {} // only possible, and needed, for root
        const int fd = open(copy.c_str(), O_RDONLY | O_CLOEXEC);
        const bool stored = fd >= 0 && fchmod(fd, s.st_mode & 07777) == 0 && fsync(fd) == 0;
        if (fd >= 0) close(fd);
        if (!stored || rename(copy.c_str(), real.c_str())) throw Error("cannot replace " + path + ": " + std::strerror(errno));
    } catch (...) {
        unlink(copy.c_str());
        throw;
    }
}

namespace {

using Picture = TagLib::FLAC::Picture; // also ID3v2's kinds of picture, by the same numbers

TagLib::ID3v2::Tag* id3(TagLib::File* f) {
    if (auto* x = dynamic_cast<TagLib::MPEG::File*>(f)) return x->ID3v2Tag(true);
    if (auto* x = dynamic_cast<TagLib::RIFF::WAV::File*>(f)) return x->ID3v2Tag();
    if (auto* x = dynamic_cast<TagLib::RIFF::AIFF::File*>(f)) return x->tag();
    return nullptr;
}
TagLib::APE::Tag* ape(TagLib::File* f, bool create) {
    if (auto* x = dynamic_cast<TagLib::WavPack::File*>(f)) return x->APETag(create);
    if (auto* x = dynamic_cast<TagLib::APE::File*>(f)) return x->APETag(create);
    if (auto* x = dynamic_cast<TagLib::MPC::File*>(f)) return x->APETag(create);
    return nullptr;
}
TagLib::Ogg::XiphComment* xiph(TagLib::File* f) {
    return dynamic_cast<TagLib::Ogg::File*>(f) ? dynamic_cast<TagLib::Ogg::XiphComment*>(f->tag()) : nullptr;
}

std::string mimeOf(const TagLib::ByteVector& d) {
    return d.startsWith("\x89PNG") ? "image/png" : d.startsWith("GIF8") ? "image/gif" : d.startsWith("BM") ? "image/bmp" : "image/jpeg";
}
std::unique_ptr<Picture> picture(const TagLib::ByteVector& data, int type, const TagLib::String& description, const std::string& mime = "") {
    auto p = std::make_unique<Picture>();
    p->setData(data);
    p->setType(Picture::Type(type));
    p->setDescription(description);
    p->setMimeType(str(mime.find('/') == mime.npos ? mimeOf(data) : mime));
    return p;
}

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
    if (auto* t = ape(f, false))
        for (const char* key : {"COVER ART (FRONT)", "COVER ART (BACK)"}) {
            const auto item = t->itemListMap().find(key);
            if (item == t->itemListMap().end()) continue;
            const TagLib::ByteVector data = item->second.binaryData(); // a file name, a zero, the picture
            const int zero = data.find('\0');
            if (zero >= 0) out.push_back(picture(data.mid(unsigned(zero) + 1), key[11] == 'F' ? Picture::FrontCover : Picture::BackCover, {}));
        }
    return out;
}

} // namespace

std::vector<PictureData> readPictures(const std::string& path) {
    prepare();
    std::vector<PictureData> out;
    const TagLib::FileRef ref(path.c_str(), false);
    if (!ref.isNull())
        for (auto& p : pictures(ref.file())) out.push_back({std::string(p->data().data(), p->data().size()), p->type() == Picture::FrontCover});
    return out;
}

void copyPictures(const std::string& from, const std::string& to) {
    prepare();
    const TagLib::FileRef in(from.c_str(), false);
    if (in.isNull()) return;
    const auto all = pictures(in.file());
    if (all.empty()) return;
    TagLib::FileRef out(to.c_str(), false);
    if (out.isNull()) throw Error("cannot write to " + to);
    TagLib::File* f = out.file();
    TagLib::MP4::CoverArtList covers;
    for (auto& p : all) {
        const std::string mime = p->mimeType().to8Bit(true);
        if (auto* x = dynamic_cast<TagLib::FLAC::File*>(f)) x->addPicture(new Picture(p->render())); // takes it over
        else if (auto* c = xiph(f)) c->addPicture(new Picture(p->render()));
        else if (auto* t = id3(f)) {
            auto* frame = new TagLib::ID3v2::AttachedPictureFrame;
            frame->setPicture(p->data());
            frame->setType(TagLib::ID3v2::AttachedPictureFrame::Type(p->type()));
            frame->setDescription(p->description());
            frame->setMimeType(p->mimeType());
            t->addFrame(frame); // takes it over
        } else if (dynamic_cast<TagLib::MP4::File*>(f)) {
            using Art = TagLib::MP4::CoverArt;
            covers.append(Art(mime == "image/png" ? Art::PNG : mime == "image/gif" ? Art::GIF : mime == "image/bmp" ? Art::BMP : Art::JPEG, p->data()));
        } else if (auto* a = ape(f, true)) {
            if (p->type() != Picture::FrontCover && p->type() != Picture::BackCover && all.size() > 1) continue; // no agreed name
            const bool back = p->type() == Picture::BackCover;
            TagLib::ByteVector data(mime == "image/png" ? "cover.png" : "cover.jpg");
            data.append('\0');
            data.append(p->data());
            a->setData(back ? "Cover Art (Back)" : "Cover Art (Front)", data);
        }
    }
    if (auto* x = dynamic_cast<TagLib::MP4::File*>(f)) x->tag()->setItem("covr", covers);
    if (!out.save()) throw Error("cannot write to " + to);
}

} // namespace lv::library
