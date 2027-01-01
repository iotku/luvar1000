// Bridge protocol. Compiled by both the native client and the Wine worker,
// so it must stay plain C++17 with no platform headers. See docs/bridge-protocol.md.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lv::bridge {

static_assert(sizeof(float) == 4 && sizeof(double) == 8);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "The bridge protocol assumes a little-endian host"
#endif

constexpr uint32_t kMagic = 0x3252564C; // "LVR2"
constexpr uint32_t kVersion = 30;
constexpr uint32_t kMaxPayload = 64u << 20;
constexpr uint32_t kMaxChannels = 32;
constexpr size_t kGuidSize = 16;

enum class Msg : uint32_t {
    Hello = 1, ListDsps, SetChain, Process, Reset, GetPreset, SetPreset, Configure, Quit,
    ListInputs = 20, OpenInput, ReadInput, SeekInput, CloseInput,
    ListSettings = 30, OpenSettings, RaiseWindow,
    ListViewers = 40, OpenViewer, SetPlayer, Plays, CloseWindow, Listens, Listen, ListFolder, FindArtwork, ListVersions,
    ShowPage = 60, PageInput, ApplyPages, ResetPage, SetColours, SetScreen,
    ListVisuals = 70, OpenVisual, ShowPanel, Sound, Film, FilmFrom, FilmStep,
    ListCommands = 80, RunCommand, Answer, ListEntries, TagsAnswered, ListMain, RunMain,
    ListDescribed = 90, OpenDescribed, ViewInput, SetLibrary,
    Ok = 100, Error, DspList, Audio, Preset, InputList, InputOpened, SettingsList, SettingsClosed, ViewerList, FolderList, PageShown, Artwork, VersionList, VisualList, CommandList, EntryList, DescribedList, ViewOpened, MainList,
    PresetChanged = 200, Command, Picture, Choices, Copied, Menu, PanelChanged, StageSwitched, Question, Typing, FilmDrawn, View,
};

enum ProcessFlags : uint32_t { kEndOfTrack = 1, kFlush = 2 };
enum InputFlags : uint32_t { kNoSeeking = 1, kNoLooping = 2, kPlayback = 4, kDop = 64 }; // the SDK's values
// The SACD decoders send PCM whenever kPlayback is set, and older ones ignore kDop. This asks
// them for DSD as DoP. The second bit is private to those decoders.
constexpr uint32_t kDsd = kDop | 1u << 17;

struct Header {
    uint32_t magic, type, id, size;
};
static_assert(sizeof(Header) == 16);

using Bytes = std::vector<uint8_t>;

// Interleaved samples. f64 on the wire: it holds 32-bit integer sources exactly and
// is the native sample type of 64-bit components.
struct Chunk {
    uint32_t rate = 0, channels = 0, channelMask = 0;
    std::vector<double> samples;
    size_t frames() const { return channels ? samples.size() / channels : 0; }
};

struct ProtocolError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Writer {
public:
    Bytes data;
    void raw(const void* p, size_t n) {
        auto b = static_cast<const uint8_t*>(p);
        data.insert(data.end(), b, b + n);
    }
    void u32(uint32_t v) { raw(&v, 4); }
    void f64(double v) { raw(&v, 8); }
    void str(const std::string& s) { u32(uint32_t(s.size())); raw(s.data(), s.size()); }
    void blob(const Bytes& b) { u32(uint32_t(b.size())); raw(b.data(), b.size()); }
    void chunks(const std::vector<Chunk>& list) {
        u32(uint32_t(list.size()));
        for (const auto& c : list) {
            u32(c.rate); u32(c.channels); u32(c.channelMask); u32(uint32_t(c.frames()));
            raw(c.samples.data(), c.frames() * c.channels * sizeof(double));
        }
    }
};

class Reader {
public:
    Reader(const uint8_t* p, size_t n) : p_(p), left_(n) {}
    explicit Reader(const Bytes& b) : Reader(b.data(), b.size()) {}
    size_t left() const { return left_; }
    void raw(void* out, size_t n) {
        if (n > left_) throw ProtocolError("payload is truncated");
        if (n) std::memcpy(out, p_, n);
        p_ += n; left_ -= n;
    }
    uint32_t u32() { uint32_t v; raw(&v, 4); return v; }
    double f64() { double v; raw(&v, 8); return v; }
    // A count of items that each take at least minSize bytes; bounds allocations.
    uint32_t count(size_t minSize) {
        uint32_t n = u32();
        if (n > left_ / minSize) throw ProtocolError("item count exceeds payload");
        return n;
    }
    std::string str() { std::string s(count(1), '\0'); raw(s.data(), s.size()); return s; }
    Bytes blob() { Bytes b(count(1)); raw(b.data(), b.size()); return b; }
    std::vector<Chunk> chunks() {
        std::vector<Chunk> list(count(16));
        for (auto& c : list) {
            c.rate = u32(); c.channels = u32(); c.channelMask = u32();
            uint32_t frames = u32();
            if (!c.rate || !c.channels || c.channels > kMaxChannels) throw ProtocolError("bad chunk format");
            uint64_t n = uint64_t(frames) * c.channels;
            if (n > left_ / sizeof(double)) throw ProtocolError("chunk exceeds payload");
            c.samples.resize(size_t(n));
            raw(c.samples.data(), size_t(n) * sizeof(double));
        }
        return list;
    }
    void end() const { if (left_) throw ProtocolError("unexpected trailing bytes"); }

private:
    const uint8_t* p_;
    size_t left_;
};

// A page of preferences that the player shows in its own window. The worker draws it where nobody sees
// it and sends pictures of it; what the user does to them comes back. Points are pixels of the page.
struct PageInput {
    enum Kind : uint32_t { Move, Press, Release, DoubleClick, Wheel, KeyDown, KeyUp, Text, Focus, Blur, Size, Hide, Choose, Drawn };
    enum Held : uint32_t { Left = 1, Right = 2, Shift = 4, Control = 8, Middle = 16, Alt = 32 }; // the first five as in Windows
    uint32_t kind = Move;
    int32_t x = 0, y = 0; // Size: width and height. For a panel, the text is a file for its pictures from then on, if there is one, and the code its number
    uint32_t held = 0;
    int32_t code = 0;     // the button (one of Held), how far the wheel went (120 a step), the key as Windows numbers them, or which choice (-1: none).
                          // Drawn: a panel sends its next picture only after this
    std::string text;
};
inline void put(Writer& w, const PageInput& i) { w.u32(i.kind); w.u32(uint32_t(i.x)); w.u32(uint32_t(i.y)); w.u32(i.held); w.u32(uint32_t(i.code)); w.str(i.text); }
inline void get(Reader& r, PageInput& i) { i.kind = r.u32(); i.x = int32_t(r.u32()); i.y = int32_t(r.u32()); i.held = r.u32(); i.code = int32_t(r.u32()); i.text = r.str(); }

// The part of a page that changed
struct PagePicture {
    uint32_t page = 0, width = 0, height = 0; // of all of it
    uint32_t x = 0, y = 0, w = 0, h = 0;
    Bytes pixels; // rows from the top, 4 bytes each: blue, green, red, unused
    // Of a panel, if both have a file in memory. It has room for kPanelPlaces pictures of the whole panel, and the worker never
    // draws on the last one that it sent
    uint32_t place = 0; // from 1 on: which of those it is, all of it. 0: only the pixels above
    uint32_t file = 0;  // its number, from Msg::ShowPanel or the last PageInput::Size
    std::shared_ptr<const uint8_t> there = {}; // the player's view of that place
    const uint8_t* row(uint32_t y) const { return there ? there.get() + (size_t(this->y + y) * width + x) * 4 : pixels.data() + size_t(y) * w * 4; } // of the part
};
constexpr uint32_t kPanelPlaces = 2;
constexpr uint32_t kMaxPage = 3840; // pixels each way
inline void put(Writer& w, const PagePicture& p) { for (uint32_t v : {p.page, p.width, p.height, p.x, p.y, p.w, p.h}) w.u32(v); w.blob(p.pixels); w.u32(p.place); w.u32(p.file); }
inline void get(Reader& r, PagePicture& p) {
    for (uint32_t* v : {&p.page, &p.width, &p.height, &p.x, &p.y, &p.w, &p.h}) *v = r.u32();
    p.pixels = r.blob();
    p.place = r.u32();
    p.file = r.u32();
    if (p.width > kMaxPage || p.height > kMaxPage || p.w > p.width || p.h > p.height || p.x > p.width - p.w || p.y > p.height - p.h || p.place > kPanelPlaces || p.pixels.size() != (p.place ? 0 : size_t(p.w) * p.h * 4))
        throw ProtocolError("bad picture");
}
// A drop-down list, which the player shows itself. PageInput::Choose answers
struct PageChoices { uint32_t page = 0; int32_t x = 0, y = 0, width = 0, current = -1; std::vector<std::string> names; };

// A menu, which the player shows as well. PageInput::Choose answers with the number of the entry, counting all from
// 0 in the order they are sent: each one before those of its submenu
struct MenuEntry {
    enum Flags : uint32_t { Off = 1, Checked = 2, Separator = 4, Radio = 8, Hidden = 16 }; // Radio: how it is marked if Checked. Hidden: only there so that the numbers of the others are right
    std::string text; // with & before the letter to press
    uint32_t flags = 0;
    std::vector<MenuEntry> entries; // of its submenu, if any
};
struct PageMenu { uint32_t page = 0; int32_t x = 0, y = 0; std::vector<MenuEntry> entries; };
constexpr int kDeepestMenu = 16;
inline void put(Writer& w, const std::vector<MenuEntry>& all) {
    w.u32(uint32_t(all.size()));
    for (auto& e : all) { w.str(e.text); w.u32(e.flags); put(w, e.entries); }
}
inline void get(Reader& r, std::vector<MenuEntry>& all, int depth = 0) {
    if (depth > kDeepestMenu) throw ProtocolError("menu is too deep");
    all.resize(r.count(12));
    for (auto& e : all) { e.text = r.str(); e.flags = r.u32(); get(r, e.entries, depth + 1); }
}
inline void put(Writer& w, const PageMenu& m) { w.u32(m.page); w.u32(uint32_t(m.x)); w.u32(uint32_t(m.y)); put(w, m.entries); }
inline void get(Reader& r, PageMenu& m) { m.page = r.u32(); m.x = int32_t(r.u32()); m.y = int32_t(r.u32()); get(r, m.entries); }

// For visualisations: the sound that came since the last time, also what is not heard yet. Seconds are of a clock that
// runs while something plays. If it goes back, everything starts anew.
struct SoundData {
    double now = 0;       // what is heard as this is sent
    bool running = false; // the clock
    double from = 0;      // the first frame of the sound
    std::vector<Chunk> chunks; // one after the other. None: only the clock
};
inline void put(Writer& w, const SoundData& s) { w.f64(s.now); w.u32(s.running); w.f64(s.from); w.chunks(s.chunks); }
inline void get(Reader& r, SoundData& s) { s.now = r.f64(); s.running = r.u32() != 0; s.from = r.f64(); s.chunks = r.chunks(); }

// A panel for a video: Msg::Film comes first of all, then the panel is shown and can be used as any other. Msg::FilmFrom gives it
// the pictures per second, their size, and a file for kFilmPlaces of them, or no name: they come as messages then. From then on each Msg::FilmStep, a number and SoundData, is answered by one of these.
// Its clock goes on by one picture then, and not otherwise
struct FilmPicture {
    uint32_t number = 0;
    uint32_t width = 0, height = 0;
    uint32_t place = 0; // from 1 on: which of those in the file that both have open. 0: none of them
    Bytes pixels;       // 0xFFRRGGBB in rows, all of them; none if they are in the file, or the last picture stays
    std::shared_ptr<const uint8_t> there; // the player's view of that place. It is used again kFilmPlaces pictures later
    const uint8_t* data() const { return there ? there.get() : pixels.empty() ? nullptr : pixels.data(); }
};
constexpr uint32_t kFilmPlaces = 8; // so there may be one less that is asked for and not used yet
inline void put(Writer& w, const FilmPicture& p) { for (const uint32_t v : {p.number, p.width, p.height, p.place}) w.u32(v); w.blob(p.pixels); }
inline void check(const FilmPicture& p) {
    if (p.width > kMaxPage || p.height > kMaxPage || (!p.pixels.empty() && p.pixels.size() != size_t(p.width) * p.height * 4)) throw ProtocolError("a picture of a film has the wrong size");
    if (p.place > kFilmPlaces || (p.place && !p.pixels.empty())) throw ProtocolError("a picture of a film is in the wrong place");
}
inline void get(Reader& r, FilmPicture& p) { p.number = r.u32(); p.width = r.u32(); p.height = r.u32(); p.place = r.u32(); p.pixels = r.blob(); r.end(); check(p); }

// How the player looks, for the windows of components
struct Colours {
    bool dark = false;
    std::vector<std::pair<uint32_t, uint32_t>> system; // the number that Windows has for a colour (COLOR_...), and 0xRRGGBB
    bool operator==(const Colours& o) const { return dark == o.dark && system == o.system; }
};
inline void put(Writer& w, const Colours& c) {
    w.u32(c.dark);
    w.u32(uint32_t(c.system.size()));
    for (auto& [which, colour] : c.system) { w.u32(which); w.u32(colour); }
}
inline void get(Reader& r, Colours& c) {
    c.dark = r.u32() != 0;
    c.system.resize(r.count(8));
    for (auto& [which, colour] : c.system) { which = r.u32(); colour = r.u32(); }
}

// Which screen the player is on: where the middle of it is, in 65536ths of the width and height of all screens together
struct Screen {
    uint32_t x = 0, y = 0;
    bool used = false; // one of its windows has the focus, so those of components are to be above them
    bool operator==(const Screen& o) const { return x == o.x && y == o.y && used == o.used; }
};
inline void put(Writer& w, const Screen& s) { w.u32(s.x); w.u32(s.y); w.u32(s.used); }
inline void get(Reader& r, Screen& s) { s.x = std::min(r.u32(), 65536u); s.y = std::min(r.u32(), 65536u); s.used = r.u32() != 0; }

// What a component's window and the player tell each other. The worker keeps a copy of the playlists,
// as components expect answers at once. Playlists go by keys: the player chooses small ones, the
// worker those from kWorkerKeys on, for playlists that a component creates.
constexpr uint32_t kWorkerKeys = 1u << 31, kEnd = UINT32_MAX;
using Fields = std::vector<std::pair<std::string, std::string>>; // a tag with several values repeats

struct TrackData {
    std::string path; // of a Linux file, or an address
    uint32_t subsong = 0;
    bool known = false; // whether the rest says anything
    double length = 0;  // seconds; 0 if unknown
    double trackGain = NAN, albumGain = NAN, trackPeak = NAN, albumPeak = NAN; // decibels, linear; NaN if absent
    Fields tech, tags;
};

struct PlayerState {
    bool entries = false; // the addresses are there
    uint32_t number = 0;  // of what this worker was told, from 1 on
    struct List {
        uint32_t key = 0;
        std::string name;
        uint32_t count = 0;
        bool changed = false; // since the last time; only then addresses are given
        bool more = false;    // it has some, which are only sent once a component wants to know them: see PlayerCommand::Entries
        std::vector<std::pair<uint32_t, TrackData>> addresses; // entries that are no files, by index
        // Those that add() took, as they are sent: a long playlist would take several times as much in addresses
        Bytes packed{};
        uint32_t packedCount = 0;
        void add(uint32_t index, const std::string& path, uint32_t subsong);
    };
    uint32_t commands = 0; // how many of the worker's have been carried out; kEnd: that does not matter
    uint32_t active = 0;   // key
    std::vector<List> lists;
    uint32_t playing = 0, index = kEnd; // the entry, if it is in a playlist
    bool on = false, paused = false, canSeek = false;
    double position = 0;
    uint32_t started = 0; // counts the tracks, so that one that is repeated is a new one
    bool reported = false; // another worker heard of this one already
    TrackData track; // a file has its Windows path here
    bool chooses = false; // what follows is told; otherwise it is as before
    std::vector<std::pair<uint32_t, TrackData>> chosen; // the entries of the active playlist that are selected
    std::vector<std::string> library; // its folders, which may be addresses
};

// What became of a PlayerCommand::Tag. The values are those of the SDK
enum class TagResult : uint32_t { Written = 0, Refused, Failed };

struct PlayerCommand {
    enum Kind : uint32_t { Create = 1, Remove, Rename, Insert, Erase, Activate, Focus, Play, Resume, Stop, Pause, Next, Previous, Random, Seek, Tag,
                          Preferences, // the page called name: its place in the tree, each part on a line of its own
                          Entries, // asks for all entries, now and whenever they change. Not counted in PlayerState::commands
                          Help, // on title formatting
                          Selection, // asks for what is selected, now and whenever that changes. Not counted either
                          Dropped, // tracks that the user dragged out of a window of a component, and let go just now
                          Library, // asks for all tracks of the library, now and what changes from then on. Not counted either
                          Copy }; // puts the text in name on the clipboard. Not counted either
    uint32_t kind = 0, list = 0;
    uint32_t index = kEnd;         // of the playlist (Create) or entry. Tag: a number for the answer, TagsAnswered
    std::string name;              // Create, Rename, Preferences, Copy
    std::vector<uint32_t> entries; // Erase
    std::vector<TrackData> tracks; // Insert, Dropped. Tag: those whose files are to be changed, with only the tags that change, in
                                   // all their values; a single empty one means that the tag goes
    double seconds = 0;            // Seek
};

inline void put(Writer& w, const Fields& f) {
    w.u32(uint32_t(f.size()));
    for (auto& [name, value] : f) { w.str(name); w.str(value); }
}
inline void get(Reader& r, Fields& f) {
    f.resize(r.count(8));
    for (auto& [name, value] : f) { name = r.str(); value = r.str(); }
}
inline void put(Writer& w, const TrackData& t) {
    w.str(t.path); w.u32(t.subsong); w.u32(t.known);
    if (!t.known) return;
    for (double v : {t.length, t.trackGain, t.albumGain, t.trackPeak, t.albumPeak}) w.f64(v);
    put(w, t.tech); put(w, t.tags);
}
inline void get(Reader& r, TrackData& t) {
    t.path = r.str(); t.subsong = r.u32(); t.known = r.u32() != 0;
    if (!t.known) return;
    for (double* v : {&t.length, &t.trackGain, &t.albumGain, &t.trackPeak, &t.albumPeak}) *v = r.f64();
    get(r, t.tech); get(r, t.tags);
}
inline void PlayerState::List::add(uint32_t index, const std::string& path, uint32_t subsong) {
    Writer w;
    w.data = std::move(packed);
    TrackData t;
    t.path = path;
    t.subsong = subsong;
    w.u32(index); put(w, t);
    packed = std::move(w.data);
    ++packedCount;
}
inline void put(Writer& w, const PlayerState& s) {
    w.u32(s.entries); w.u32(s.number); w.u32(s.commands); w.u32(s.active);
    w.u32(uint32_t(s.lists.size()));
    for (auto& l : s.lists) {
        w.u32(l.key); w.str(l.name); w.u32(l.count); w.u32(l.changed); w.u32(l.more);
        w.u32(uint32_t(l.addresses.size()) + l.packedCount);
        for (auto& [i, t] : l.addresses) { w.u32(i); put(w, t); }
        w.data.insert(w.data.end(), l.packed.begin(), l.packed.end());
    }
    w.u32(s.playing); w.u32(s.index); w.u32(s.on); w.u32(s.paused); w.u32(s.canSeek); w.f64(s.position); w.u32(s.started); w.u32(s.reported);
    put(w, s.track);
    w.u32(s.chooses);
    w.u32(uint32_t(s.chosen.size()));
    for (auto& [i, t] : s.chosen) { w.u32(i); put(w, t); }
    w.u32(uint32_t(s.library.size()));
    for (auto& f : s.library) w.str(f);
}
inline void get(Reader& r, PlayerState& s) {
    s.entries = r.u32() != 0; s.number = r.u32(); s.commands = r.u32(); s.active = r.u32();
    s.lists.resize(r.count(24));
    for (auto& l : s.lists) {
        l.key = r.u32(); l.name = r.str(); l.count = r.u32(); l.changed = r.u32() != 0; l.more = r.u32() != 0;
        l.addresses.resize(r.count(16));
        for (auto& [i, t] : l.addresses) { i = r.u32(); get(r, t); }
    }
    s.playing = r.u32(); s.index = r.u32(); s.on = r.u32() != 0; s.paused = r.u32() != 0; s.canSeek = r.u32() != 0; s.position = r.f64(); s.started = r.u32(); s.reported = r.u32() != 0;
    get(r, s.track);
    s.chooses = r.u32() != 0;
    s.chosen.resize(r.count(16));
    for (auto& [i, t] : s.chosen) { i = r.u32(); get(r, t); }
    s.library.resize(r.count(4));
    for (auto& f : s.library) f = r.str();
}
// Of the library: at first all of it, later what is different. In several parts, as it may be large
struct LibraryPart {
    std::vector<uint64_t> gone;    // trackKey() of those that are not there any more
    std::vector<TrackData> tracks; // new ones, and others for those that are known
    bool last = false;
};
inline uint64_t hashOf(std::string_view s, uint64_t h = 14695981039346656037u) { // FNV-1a. The end counts, too
    for (const unsigned char c : s) h = (h ^ c) * 1099511628211u;
    return (h ^ 0xff) * 1099511628211u;
}
inline uint64_t trackKey(const std::string& path, uint32_t subsong) { return hashOf(path, hashOf(std::to_string(subsong))); }
inline void put(Writer& w, const LibraryPart& p) {
    w.u32(uint32_t(p.gone.size()));
    for (const uint64_t k : p.gone) { w.u32(uint32_t(k)); w.u32(uint32_t(k >> 32)); }
    w.u32(uint32_t(p.tracks.size()));
    for (auto& t : p.tracks) put(w, t);
    w.u32(p.last);
}
inline void get(Reader& r, LibraryPart& p) {
    p.gone.resize(r.count(8));
    for (uint64_t& k : p.gone) { k = r.u32(); k |= uint64_t(r.u32()) << 32; }
    p.tracks.resize(r.count(12));
    for (auto& t : p.tracks) get(r, t);
    p.last = r.u32() != 0;
}
inline void put(Writer& w, const PlayerCommand& c) {
    w.u32(c.kind); w.u32(c.list); w.u32(c.index); w.str(c.name);
    w.u32(uint32_t(c.entries.size()));
    for (uint32_t i : c.entries) w.u32(i);
    w.u32(uint32_t(c.tracks.size()));
    for (auto& t : c.tracks) put(w, t);
    w.f64(c.seconds);
}
inline void get(Reader& r, PlayerCommand& c) {
    c.kind = r.u32(); c.list = r.u32(); c.index = r.u32(); c.name = r.str();
    c.entries.resize(r.count(4));
    for (uint32_t& i : c.entries) i = r.u32();
    c.tracks.resize(r.count(12));
    for (auto& t : c.tracks) get(r, t);
    c.seconds = r.f64();
}

// What a component does with tracks, in their menu
struct TrackCommand {
    std::string id;                // 32 hex digits
    std::string name, about;
    std::vector<std::string> menu; // the menus that it is in, from the outside
    bool usual = true;             // whether it is there unless the user wants it
    bool group = false;            // a menu whose entries depend on the tracks, or may be one
    bool operator==(const TrackCommand& o) const { return id == o.id && name == o.name && about == o.about && menu == o.menu && usual == o.usual && group == o.group; }
};
// The way to an entry of such a menu, from the outside. The menu is made anew for each use, so the name says whether the number still holds
struct MenuStep { uint32_t index = 0; std::string name; };
using MenuWay = std::vector<MenuStep>;
inline void put(Writer& w, const MenuWay& way) { w.u32(uint32_t(way.size())); for (auto& s : way) { w.u32(s.index); w.str(s.name); } }
inline void get(Reader& r, MenuWay& way) { way.resize(r.count(8)); for (auto& s : way) { s.index = r.u32(); s.name = r.str(); } }
inline void put(Writer& w, const TrackCommand& c) {
    w.str(c.id); w.str(c.name); w.str(c.about); w.u32(c.usual); w.u32(c.group);
    w.u32(uint32_t(c.menu.size()));
    for (auto& m : c.menu) w.str(m);
}
inline void get(Reader& r, TrackCommand& c) {
    c.id = r.str(); c.name = r.str(); c.about = r.str(); c.usual = r.u32() != 0; c.group = r.u32() != 0;
    c.menu.resize(r.count(4));
    for (auto& m : c.menu) m = r.str();
}

// What a component has in the menus of the player's window
struct MainCommand {
    std::string id;                // 32 hex digits
    std::string name, about;       // the name stays the same, for keys
    std::string text;              // as the menu has it now
    std::vector<std::string> menu; // "File", "Edit", "View", "Playback", "Library" or "Help", then the menus in it
    uint32_t flags = 0;            // MenuEntry::Checked, Radio, and Hidden: only for keys
    bool operator==(const MainCommand& o) const { return id == o.id && name == o.name && about == o.about && text == o.text && menu == o.menu && flags == o.flags; }
};
inline void put(Writer& w, const std::vector<MainCommand>& all) {
    w.u32(uint32_t(all.size()));
    for (auto& c : all) {
        w.str(c.id); w.str(c.name); w.str(c.about); w.str(c.text); w.u32(c.flags);
        w.u32(uint32_t(c.menu.size()));
        for (auto& m : c.menu) w.str(m);
    }
}
inline void get(Reader& r, std::vector<MainCommand>& all) {
    all.resize(r.count(24));
    for (auto& c : all) {
        c.id = r.str(); c.name = r.str(); c.about = r.str(); c.text = r.str(); c.flags = r.u32();
        c.menu.resize(r.count(4));
        for (auto& m : c.menu) m = r.str();
    }
}

// Components that work on the sound of a track, of whatever kind, get it from the player's decoders. It also asks servers for them
struct SourceQuestion {
    enum Kind : uint32_t { Open = 1, Read, Seek, Close, Cover, Web,
                          More }; // the next part of what a Web with parts gets, whose number is source. Empty at the end
    enum Which : uint32_t { Front, Back, Disc, Artist };
    uint32_t number = 0; // the Answer has the same. There is none to Close
    uint32_t kind = 0;
    uint32_t source = 0; // the number of the question that opened it; not for Open. Cover: which. Close also gives up a Web
    std::string path;    // Open and Cover: a Linux file, or an address. Web: http or https
    uint32_t subsong = 0;
    double seconds = 0;  // Seek; Read: how much at least, unless it ends before
    std::string method, headers; // Web: GET or POST; lines that each end in a line break
    Bytes body;          // Web: for POST
    bool parts = false;  // Web: the answer comes as soon as its headers are there, without a body, for which More asks. For files, which may be larger than a message. Ends with an empty part or Close
};
struct SourceAnswer {
    uint32_t number = 0;
    std::string problem;       // why not, if so
    bool canSeek = false;      // Open
    TrackData track;           // Open
    std::vector<Chunk> chunks; // Read; none at the end
    Bytes picture;             // Cover: a JPEG or PNG file; empty if there is none
    std::string status, headers; // Web: such as "200 OK", also if the server refuses; as above
    Bytes body;                // Web, More
};
inline void put(Writer& w, const SourceQuestion& q) { w.u32(q.number); w.u32(q.kind); w.u32(q.source); w.str(q.path); w.u32(q.subsong); w.f64(q.seconds); w.str(q.method); w.str(q.headers); w.blob(q.body); w.u32(q.parts); }
inline void get(Reader& r, SourceQuestion& q) { q.number = r.u32(); q.kind = r.u32(); q.source = r.u32(); q.path = r.str(); q.subsong = r.u32(); q.seconds = r.f64(); q.method = r.str(); q.headers = r.str(); q.body = r.blob(); q.parts = r.u32() != 0; }
inline void put(Writer& w, const SourceAnswer& a) { w.u32(a.number); w.str(a.problem); w.u32(a.canSeek); put(w, a.track); w.chunks(a.chunks); w.blob(a.picture); w.str(a.status); w.str(a.headers); w.blob(a.body); }
inline void get(Reader& r, SourceAnswer& a) { a.number = r.u32(); a.problem = r.str(); a.canSeek = r.u32() != 0; get(r, a.track); a.chunks = r.chunks(); a.picture = r.blob(); a.status = r.str(); a.headers = r.str(); a.body = r.blob(); }

// Windows that a component describes and the player draws: see native/component/luvar_ui.h, whose structures these are.
// ListDescribed (component) is answered by DescribedList. OpenDescribed (component, id) by ViewOpened, a number for that window, and
// ViewEvents about it follow. For what the user does in it, the player sends ViewInput, which has no answer but further ViewEvents.
struct Described {
    enum Kind : uint32_t { Page = 1, Tree, Text };
    uint32_t kind = Page;
    std::string id;                 // 32 hex digits, as that of a TrackCommand
    std::string name;
    std::vector<std::string> place; // Page: in the tree of preferences, itself included
};
inline void put(Writer& w, const Described& d) { w.u32(d.kind); w.str(d.id); w.str(d.name); w.u32(uint32_t(d.place.size())); for (auto& p : d.place) w.str(p); }
inline void get(Reader& r, Described& d) { d.kind = r.u32(); d.id = r.str(); d.name = r.str(); d.place.resize(r.count(4)); for (auto& p : d.place) p = r.str(); }

struct ViewInput {
    enum Kind : uint32_t {
        Close = 1,
        // Page and dialog
        Changed,  // control id, text
        Pressed,  // control id
        Checked,  // control id, row, column: 1 if it is on now
        Edited,   // control id, row, column, text
        Apply,    // answered by a ViewEvent::Applied with the same number. A dialog that could be applied closes
        Reset,
        // Tree and text. Those with a number are answered by a ViewEvent that has it, or given up by GiveUp
        Rows,     // number; those below id that match text
        Tracks,   // number; of ids
        Picture,  // number; id, row: how many pixels
        Menu,     // number; for ids
        Command,  // id: of the entry; ids
        Selected, // ids
        GiveUp,   // number
    };
    uint32_t view = 0, kind = 0, number = 0;
    std::string id, text;
    uint32_t row = 0, column = 0;
    std::vector<std::string> ids;
};
inline void put(Writer& w, const ViewInput& i) {
    w.u32(i.view); w.u32(i.kind); w.u32(i.number); w.str(i.id); w.str(i.text); w.u32(i.row); w.u32(i.column);
    w.u32(uint32_t(i.ids.size()));
    for (auto& id : i.ids) w.str(id);
}
inline void get(Reader& r, ViewInput& i) {
    i.view = r.u32(); i.kind = r.u32(); i.number = r.u32(); i.id = r.str(); i.text = r.str(); i.row = r.u32(); i.column = r.u32();
    i.ids.resize(r.count(4));
    for (auto& id : i.ids) id = r.str();
}

struct ViewControl { // luvar::control
    uint32_t kind = 0, flags = 0;
    std::string id, label, value, help, suffix;
    double least = 0, most = 0, step = 1;
    std::vector<std::string> options, cells;
    std::vector<uint8_t> checked; // one for each row, or none
};
struct ViewRow { uint32_t flags = 0; std::string id, text, detail, picture; }; // luvar::row
struct ViewLine { double from = -1; std::string text, below; };                // luvar::text_line
struct ViewMenuEntry { std::string id, text; uint32_t flags = 0; std::vector<ViewMenuEntry> entries; }; // of its submenu, if any

struct ViewEvent {
    enum Kind : uint32_t {
        Controls = 1, // all of them, as they are now, and whether there are changes. The player keeps the cursor where it is
        Applied,      // number; problem if it could not be
        Rows,         // number; rows, or problem
        RowsChanged,  // of a tree: those below id, "" for all. Asked for again if they are shown
        Tracks,       // number; tracks, or problem
        Picture,      // number; a JPEG or PNG file, empty if there is none
        Menu,         // number
        Lines,        // of a text: all of them, and its title
        Dialog,       // the component opens one, with title; view is its number, from kWorkerKeys on. Controls follow
        Show,         // the player is to show what has that id, see Described. No view
        Closed,       // by the component. The view is not used again
        Status,       // of a tree: title is shown below it, changes: as a warning. Only from components for Linux
    };
    uint32_t view = 0, kind = 0, number = 0;
    std::string id, title, problem;
    bool changes = false;
    std::vector<ViewControl> controls;
    std::vector<ViewRow> rows;
    std::vector<ViewLine> lines;
    std::vector<ViewMenuEntry> menu;
    std::vector<TrackData> tracks;
    Bytes picture;
};
inline void put(Writer& w, const std::vector<std::string>& all) { w.u32(uint32_t(all.size())); for (auto& s : all) w.str(s); }
inline void get(Reader& r, std::vector<std::string>& all) { all.resize(r.count(4)); for (auto& s : all) s = r.str(); }
inline void put(Writer& w, const std::vector<ViewMenuEntry>& all) {
    w.u32(uint32_t(all.size()));
    for (auto& e : all) { w.str(e.id); w.str(e.text); w.u32(e.flags); put(w, e.entries); }
}
inline void get(Reader& r, std::vector<ViewMenuEntry>& all, int depth = 0) {
    if (depth > kDeepestMenu) throw ProtocolError("menu is too deep");
    all.resize(r.count(16));
    for (auto& e : all) { e.id = r.str(); e.text = r.str(); e.flags = r.u32(); get(r, e.entries, depth + 1); }
}
inline void put(Writer& w, const ViewEvent& e) {
    w.u32(e.view); w.u32(e.kind); w.u32(e.number); w.str(e.id); w.str(e.title); w.str(e.problem); w.u32(e.changes);
    w.u32(uint32_t(e.controls.size()));
    for (auto& c : e.controls) {
        w.u32(c.kind); w.u32(c.flags);
        for (auto* s : {&c.id, &c.label, &c.value, &c.help, &c.suffix}) w.str(*s);
        for (const double v : {c.least, c.most, c.step}) w.f64(v);
        put(w, c.options); put(w, c.cells); w.blob(c.checked);
    }
    w.u32(uint32_t(e.rows.size()));
    for (auto& row : e.rows) { w.u32(row.flags); for (auto* s : {&row.id, &row.text, &row.detail, &row.picture}) w.str(*s); }
    w.u32(uint32_t(e.lines.size()));
    for (auto& l : e.lines) { w.f64(l.from); w.str(l.text); w.str(l.below); }
    put(w, e.menu);
    w.u32(uint32_t(e.tracks.size()));
    for (auto& t : e.tracks) put(w, t);
    w.blob(e.picture);
}
inline void get(Reader& r, ViewEvent& e) {
    e.view = r.u32(); e.kind = r.u32(); e.number = r.u32(); e.id = r.str(); e.title = r.str(); e.problem = r.str(); e.changes = r.u32() != 0;
    e.controls.resize(r.count(64));
    for (auto& c : e.controls) {
        c.kind = r.u32(); c.flags = r.u32();
        for (auto* s : {&c.id, &c.label, &c.value, &c.help, &c.suffix}) *s = r.str();
        for (double* v : {&c.least, &c.most, &c.step}) *v = r.f64();
        get(r, c.options); get(r, c.cells); c.checked = r.blob();
        const size_t rows = c.options.empty() ? 0 : c.cells.size() / c.options.size();
        if ((!c.cells.empty() && (c.options.empty() || c.cells.size() % c.options.size())) || (!c.checked.empty() && c.checked.size() != rows)) throw ProtocolError("bad table");
    }
    e.rows.resize(r.count(20));
    for (auto& row : e.rows) { row.flags = r.u32(); for (auto* s : {&row.id, &row.text, &row.detail, &row.picture}) *s = r.str(); }
    e.lines.resize(r.count(16));
    for (auto& l : e.lines) { l.from = r.f64(); l.text = r.str(); l.below = r.str(); }
    get(r, e.menu);
    e.tracks.resize(r.count(12));
    for (auto& t : e.tracks) get(r, t);
    e.picture = r.blob();
}

inline Header makeHeader(Msg t, uint32_t id, size_t size) {
    if (size > kMaxPayload) throw ProtocolError("message too large");
    return {kMagic, uint32_t(t), id, uint32_t(size)};
}
inline void checkHeader(const Header& h) {
    if (h.magic != kMagic) throw ProtocolError("bad frame magic");
    if (h.size > kMaxPayload) throw ProtocolError("frame too large");
}

} // namespace lv::bridge
