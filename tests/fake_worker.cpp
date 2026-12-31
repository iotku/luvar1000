// Stands in for the Wine worker so the client can be tested without Wine.
// argv[1] selects a behaviour.
#include "bridge/protocol.h"

#include <algorithm>
#include <map>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <thread>
#include <utility>
#include <unistd.h>

using namespace lv::bridge;

static void sendRaw(const void* p, size_t n) { if (n && fwrite(p, 1, n, stdout) != n) _exit(9); }
static void send(Msg t, uint32_t id, const Bytes& b) {
    Header h = makeHeader(t, id, b.size());
    sendRaw(&h, sizeof h); sendRaw(b.data(), b.size());
    fflush(stdout);
}
static void sendError(uint32_t id, const std::string& m) { Writer w; w.str(m); send(Msg::Error, id, w.data); }

// A window that shows a library: what the user might do in it
static uint32_t key = kWorkerKeys + 5; // of the playlist it made last
static uint32_t commands = 0;
static void command(PlayerCommand c) {
    ++commands;
    Writer w;
    put(w, c);
    send(Msg::Command, 0, w.data);
}
static TrackData oneOfMany(const std::string& address, uint32_t i) { // with what a server says of each
    const auto n = [](uint32_t v) { return std::to_string(v); };
    TrackData t;
    t.path = address + "/track?id=0a8f3c1e56d84b449d5a" + n(100000000 + i) + "&suffix=flac";
    t.known = true; t.length = 180 + i % 100; t.trackGain = -7.25 - i % 10; t.albumGain = -7.9; t.trackPeak = 0.98; t.albumPeak = 1;
    t.tech = {{"codec", "FLAC"}, {"bitrate", n(900 + i % 100)}, {"samplerate", "44100"}, {"channels", "2"}, {"bitspersample", "16"}};
    t.tags = {{"ARTIST", "Some Artist " + n(i / 120)}, {"ALBUM ARTIST", "Some Artist " + n(i / 120)}, {"ALBUM", "An Album Title " + n(i / 12)}, {"TITLE", "A Song With Some Title " + n(i)},
              {"TRACKNUMBER", n(i % 12 + 1)}, {"DISCNUMBER", "1"}, {"DATE", "2001"}, {"GENRE", "Alternative Rock"}};
    return t;
}
static void browse() {
    ++key;
    PlayerCommand c;
    c.kind = PlayerCommand::Create; c.list = key; c.name = "From afar";
    command(c);
    c.kind = PlayerCommand::Insert;
    if (const char* many = std::getenv("LUVAR_FAKE_MANY")) { // the whole server, in parts
        const uint32_t all = uint32_t(std::atoi(many));
        for (uint32_t i = 0; i < all; ++i) {
            c.tracks.push_back(oneOfMany("fake://shelf", i));
            if (c.tracks.size() == 10000 || i + 1 == all) { command(c); c.tracks.clear(); }
        }
        c = {};
        c.kind = PlayerCommand::Activate; c.list = key;
        return command(c);
    }
    for (const char* title : {"One", "Two"}) {
        TrackData t;
        t.path = "fake://song?" + std::to_string(c.tracks.size() + 1);
        t.known = true; t.length = 7; t.trackGain = 0; t.tags = {{"TITLE", title}};
        c.tracks.push_back(t);
    }
    const char* file = std::getenv("LUVAR_FAKE_FILE");
    c.tracks.push_back({});
    c.tracks.back().path = "fake://elsewhere" + std::string(file ? file : "/nothing");
    command(c);
    c = {};
    c.list = key;
    c.kind = PlayerCommand::Activate; command(c);
    c.kind = PlayerCommand::Play; c.index = 1; command(c);
}
// Writes down each track it is told of
static void heard(const PlayerState& s) {
    static uint32_t last = 0;
    const char* log = std::getenv("LUVAR_FAKE_LOG");
    if (!log || !s.on || s.started == last) return;
    last = s.started;
    std::string title;
    for (auto& [name, value] : s.track.tags) if (name == "title") title = value;
    FILE* f = fopen(log, "a");
    fprintf(f, "%s|%s|%g|%d\n", s.track.path.c_str(), title.c_str(), s.track.length, int(s.reported));
    fclose(f);
}
static void notePage(uint32_t page) { // of the settings, that is wanted
    FILE* f = std::getenv("LUVAR_FAKE_PAGE") ? fopen(std::getenv("LUVAR_FAKE_PAGE"), "a") : nullptr;
    if (f) { fprintf(f, "%d ", int(page)); fclose(f); }
}
static void noteInput(const std::string& what) {
    FILE* f = std::getenv("LUVAR_FAKE_PAGE") ? fopen(std::getenv("LUVAR_FAKE_PAGE"), "a") : nullptr;
    if (f) { fprintf(f, "%s ", what.c_str()); fclose(f); }
}
static int panelFile = -1;
static uint32_t panelNumber = 0; // of that
static void picture(uint32_t page, uint32_t width, uint32_t height, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t colour) {
    PagePicture p;
    p.page = page; p.width = width; p.height = height; p.x = x; p.y = y; p.w = w; p.h = h;
    if (panelFile >= 0) { // all of it, in the place that the last one does not have
        static std::vector<uint32_t> all;
        static uint32_t last = 0;
        all.resize(size_t(width) * height);
        for (uint32_t i = 0; i < w * h; ++i) all[size_t(y + i / w) * width + x + i % w] = colour;
        last = last % kPanelPlaces + 1;
        p.place = last;
        p.file = panelNumber;
        const size_t size = all.size() * 4;
        if (pwrite(panelFile, all.data(), size, off_t((last - 1) * size)) != ssize_t(size)) exit(4);
    } else {
        p.pixels.resize(size_t(w) * h * 4);
        for (size_t i = 0; i < p.pixels.size(); i += 4) memcpy(&p.pixels[i], &colour, 4);
    }
    Writer out;
    put(out, p);
    send(Msg::Picture, 0, out.data);
}
// Whether the player has done all that, and says so
static bool told(const PlayerState& s) {
    static uint32_t whole = 0, asked = 0; // the playlist whose entries came, and the one they were asked for
    if (s.commands != commands) return false;
    for (auto& l : s.lists) {
        if (l.key != key || !l.changed) continue;
        if (s.entries && l.count == 3 && l.addresses.size() == 3 && l.addresses[1].first == 1 && l.addresses[1].second.path == "fake://song?2") whole = key;
        if (s.entries || !l.more || !l.addresses.empty() || std::exchange(asked, key) == key) continue; // they only come once they are asked for
        PlayerCommand c;
        c.kind = PlayerCommand::Entries;
        command(c);
        --commands; // this one does not count
    }
    return whole == key && s.active == key && s.on && s.playing == key && s.index == 1 && s.track.path == "fake://song?2" && s.canSeek;
}

// A command on tracks: reads each to its end, and has the player write down how long it is. One after the other
struct Job {
    uint32_t id = 0, asked = 0, source = 0;
    std::vector<TrackData> tracks;
    size_t at = 0;
    double seconds = 0;
    PlayerCommand result;

    static std::string file(std::string path) {
        if (path.rfind("Z:", 0)) return path;
        path.erase(0, 2);
        for (char& c : path) if (c == '\\') c = '/';
        return path;
    }
    void ask(uint32_t kind) {
        SourceQuestion q;
        q.number = kind == SourceQuestion::Close ? 0 : ++asked;
        q.kind = kind;
        q.source = source;
        q.seconds = 0.3;
        if (kind == SourceQuestion::Open) { q.path = file(tracks[at].path); q.subsong = tracks[at].subsong; }
        Writer w;
        put(w, q);
        send(Msg::Question, 0, w.data);
    }
    void next() {
        if (at < tracks.size()) return ask(SourceQuestion::Open);
        if (!result.tracks.empty()) command(result);
        send(Msg::Ok, std::exchange(id, 0), {});
    }
    void answered(const SourceAnswer& a) {
        if (!id || a.number != asked) return;
        TrackData t;
        t.path = file(tracks[at].path); t.subsong = tracks[at].subsong; t.known = true;
        if (!a.problem.empty()) t.tags = {{"PROBLEM", a.problem}};
        else if (!source) {
            source = a.number;
            seconds = 0;
            return ask(a.canSeek && a.track.tags == tracks[at].tags ? SourceQuestion::Seek : SourceQuestion::Read); // to 0.3 s
        } else if (a.chunks.empty() && a.number != source + 1) t.tags = {{"BPM", std::to_string(std::lround(seconds * 10))}, {"GENRE", "A"}, {"Genre", "B"}, {"COMMENT", ""}};
        else {
            for (auto& c : a.chunks) seconds += double(c.frames()) / c.rate;
            return ask(SourceQuestion::Read);
        }
        if (source) ask(SourceQuestion::Close);
        source = 0;
        result.kind = PlayerCommand::Tag;
        result.tracks.push_back(t);
        ++at;
        next();
    }
};

// While it has a name, which is until we answer
static int openFilm(std::string name) {
    std::replace(name.begin(), name.end(), '\\', '/');
    return name.empty() ? -1 : open(name.c_str() + 2, O_WRONLY);
}

static void openPanel(const std::string& name, uint32_t number) {
    if (panelFile >= 0) close(panelFile);
    panelFile = openFilm(name);
    panelNumber = number;
}

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "gain";
    if (mode == "exit") return 1;
    if (mode == "hang-start") for (;;) pause();

    Bytes preset(20, 7);
    bool off = false;                     // the DSP
    bool panel = false, drawn = false;    // a visualisation is shown, and the player has its last picture
    uint32_t visualId = 0;
    uint32_t configureId = 0, heldId = 0, viewerId = 0;
    bool listening = false;
    Job job;
    uint32_t shownPage = 0, pageWidth = 0, pageHeight = 0;
    int filmFile = -1;
    uint32_t renamed = 0;
    int processed = 0;
    struct Input { bool lengthy = false; double loudness = 0.25; int readsLeft = 0; bool slow = false; }; // an open file
    std::map<uint32_t, Input> inputs;
    uint32_t nextInput = 7;
    Header h;
    while (fread(&h, sizeof h, 1, stdin) == 1) {
        checkHeader(h);
        Bytes b(h.size);
        if (h.size && fread(b.data(), 1, h.size, stdin) != h.size) return 2;
        try {
            Reader r(b);
            Writer w;
            switch (Msg(h.type)) {
            case Msg::Hello:
                w.u32(mode == "old-version" ? 1 : kVersion); w.u32(64); w.str("fake-worker");
                send(Msg::Hello, h.id, w.data);
                break;
            case Msg::ListDsps:
                if (std::getenv("LUVAR_FAKE_NO_DSPS")) { w.u32(0); send(Msg::DspList, h.id, w.data); break; }
                w.u32(1); w.raw(preset.data(), kGuidSize); w.str("Fake " + r.str()); w.u32(1); w.blob(preset);
                send(Msg::DspList, h.id, w.data);
                break;
            case Msg::SetChain: {
                uint32_t n = r.count(8);
                while (n--) { r.str(); preset = r.blob(); off = r.u32() != 0; }
                r.end();
                send(Msg::Ok, h.id, {});
                break;
            }
            case Msg::Process: {
                ++processed;
                r.u32();
                auto chunks = r.chunks();
                r.end();
                if (mode == "crash" && processed == 3) abort();
                if (mode == "hang" && processed == 3) for (;;) pause();
                if (mode == "garbage") { sendRaw("this is not a frame at all!!", 28); fflush(stdout); break; }
                if (mode == "oversized") { Header o{kMagic, uint32_t(Msg::Audio), h.id, 0xFFFFFFFF}; sendRaw(&o, sizeof o); fflush(stdout); break; }
                if (mode == "truncated") { w.f64(0); w.u32(1); w.u32(44100); send(Msg::Audio, h.id, w.data); break; }
                if (mode == "refuse") { sendError(h.id, "component refused"); break; }
                for (auto& c : chunks) {
                    if (off) continue;
                    if (mode == "halve-rate") {
                        std::vector<double> half;
                        for (size_t f = 0; f < c.frames(); f += 2)
                            for (uint32_t ch = 0; ch < c.channels; ++ch) half.push_back(c.samples[f * c.channels + ch]);
                        c.samples = half; c.rate /= 2;
                    } else for (auto& s : c.samples) s *= 0.5;
                }
                w.f64(0.125); w.chunks(chunks);
                send(Msg::Audio, h.id, w.data);
                // The "dialog" closes after two more blocks have been played.
                if (configureId && processed >= 2) {
                    Writer p; p.u32(0); p.blob(preset);
                    send(Msg::Preset, configureId, p.data);
                    configureId = 0;
                }
                break;
            }
            case Msg::Reset: send(Msg::Ok, h.id, {}); break;
            case Msg::GetPreset: w.u32(r.u32()); w.blob(preset); send(Msg::Preset, h.id, w.data); break;
            case Msg::SetPreset: r.u32(); preset = r.blob(); send(Msg::Ok, h.id, {}); break;
            case Msg::Configure:
                configureId = h.id; processed = 0;
                if (std::getenv("LUVAR_FAKE_SWITCH")) { off = !off; Writer s; s.u32(0); s.u32(off); send(Msg::StageSwitched, 0, s.data); }
                preset.assign(20, 42);
                w.u32(0); w.blob(preset);
                send(Msg::PresetChanged, 0, w.data);
                break;
            case Msg::ListInputs: {
                const std::string dll = r.str();
                if (dll.find("only") != std::string::npos) { w.u32(0); w.u32(0); send(Msg::InputList, h.id, w.data); break; }
                w.u32(1); w.raw(preset.data(), kGuidSize); w.str("Fake " + dll); w.u32(1); w.str(std::getenv("LUVAR_FAKE_MASKS") ? std::getenv("LUVAR_FAKE_MASKS") : "*.FAKE");
                send(Msg::InputList, h.id, w.data);
                break;
            }
            case Msg::ListSettings: // one below another, which comes later
                w.u32(4);
                for (const std::vector<const char*>& page : std::vector<std::vector<const char*>>{{"Tools", "Fake", "More"}, {"Tools", "Fake"}, {"Media Library", "Fake"}, {"Advanced", "Tools", "Fake"}}) {
                    w.u32(uint32_t(page.size()));
                    for (auto* s : page) w.str(s);
                }
                send(Msg::SettingsList, h.id, w.data);
                break;
            case Msg::OpenSettings:
                r.str();
                w.u32(r.str() == "foo_fake settings");
                notePage(r.u32());
                r.end();
                if (std::getenv("LUVAR_FAKE_HOLD")) { heldId = h.id; break; } // until it is raised
                send(Msg::SettingsClosed, h.id, w.data);
                break;
            case Msg::ShowPage: // blue; clicks leave red spots, the right button asks for a choice
                r.str();
                shownPage = r.u32();
                pageWidth = std::max(r.u32(), 200u); pageHeight = std::max(r.u32(), 100u);
                noteInput("show" + std::to_string(shownPage));
                w.u32(200); w.u32(100);
                send(Msg::PageShown, h.id, w.data);
                picture(shownPage, pageWidth, pageHeight, 0, 0, pageWidth, pageHeight, 0x0000FF);
                break;
            case Msg::PageInput: {
                PageInput i;
                get(r, i);
                if (i.kind == PageInput::Press && i.code == PageInput::Left) {
                    noteInput("press" + std::to_string(i.x) + "," + std::to_string(i.y));
                    picture(shownPage, pageWidth, pageHeight, uint32_t(i.x), uint32_t(i.y), 5, 5, 0xFF0000);
                }
                if (i.kind == PageInput::Drawn) drawn = true;
                if (panel && i.kind == PageInput::Hide) noteInput("hidden");
                if (panel && i.kind == PageInput::KeyDown) noteInput("key" + std::to_string(i.code));
                if (panel && i.kind == PageInput::KeyDown && (i.code == 'T' || i.code == 'U')) { w.u32(i.code == 'T'); send(Msg::Typing, 0, w.data); break; } // as if a field had the focus, or no longer
                if (panel && i.kind == PageInput::Size) {
                    noteInput("size" + std::to_string(i.x) + "x" + std::to_string(i.y));
                    pageWidth = uint32_t(std::max(i.x, 1)); pageHeight = uint32_t(std::max(i.y, 1));
                    openPanel(i.text, uint32_t(i.code));
                    picture(0, pageWidth, pageHeight, 0, 0, pageWidth, pageHeight, 0x00FF00);
                    drawn = false;
                }
                if (i.kind == PageInput::Choose) noteInput("choice" + std::to_string(i.code)); // before the answer, which the test waits for
                if (panel && i.kind == PageInput::Choose && i.code >= 0) { w.blob({uint8_t(i.code)}); send(Msg::PanelChanged, 0, w.data); }
                if (panel && i.kind == PageInput::Press && i.code == PageInput::Right) {
                    PageMenu m{0, i.x, i.y, {{"&Bars", MenuEntry::Checked, {}}, {"", MenuEntry::Separator, {}}, {"Colours", 0, {{"Red", MenuEntry::Radio | MenuEntry::Checked, {}}, {"Blue", MenuEntry::Radio, {}}}}, {"Nothing", MenuEntry::Off, {}}}};
                    put(w, m);
                    send(Msg::Menu, 0, w.data);
                } else if (i.kind == PageInput::Press && i.code == PageInput::Right) {
                    for (uint32_t v : {shownPage, 10u, 20u, 100u, 0u, 2u}) w.u32(v);
                    w.str("One"); w.str("Two");
                    send(Msg::Choices, 0, w.data);
                }
                if (i.kind == PageInput::Text) noteInput("text" + i.text);
                if (i.kind == PageInput::KeyDown) noteInput("key" + std::to_string(i.code) + "+" + std::to_string(i.held));
                break;
            }
            case Msg::ApplyPages: noteInput("apply"); w.u32(1); send(Msg::SettingsClosed, h.id, w.data); break;
            case Msg::ResetPage: noteInput("reset"); send(Msg::Ok, h.id, {}); break;
            case Msg::SetColours: {
                Colours c;
                get(r, c);
                for (auto& [which, colour] : c.system) if (which == 15 && c.dark) noteInput("dark" + std::to_string(colour));
                break;
            }
            case Msg::SetScreen: { Screen s; get(r, s); noteInput((s.used ? "screen" : "away") + std::to_string(s.x) + "," + std::to_string(s.y)); break; }
            case Msg::ListViewers:
                if (r.str().find("plain") != std::string::npos) { w.u32(0); w.str(""); send(Msg::ViewerList, h.id, w.data); break; }
                w.u32(1); w.str("Fake library"); w.str("fake://"); send(Msg::ViewerList, h.id, w.data); break;
            case Msg::ListVisuals: {
                const std::string dll = r.str();
                if (dll.find("foo_fake") == std::string::npos) { w.u32(0); send(Msg::VisualList, h.id, w.data); break; }
                const bool only = dll.find("only") != std::string::npos; // visualisations, and nothing else
                w.u32(only ? 2 : 3);
                w.str("0123456789abcdef0123456789abcdef"); w.str("Fake visualisation"); w.u32(1);
                w.str("fedcba9876543210fedcba9876543210"); w.str("Fake window"); w.u32(0);
                if (!only) { w.str("0123456789abcdef0123456789abcdf0"); w.str("Fake words"); w.u32(2); }
                send(Msg::VisualList, h.id, w.data);
                break;
            }
            case Msg::ListCommands:
                if (const std::string dll = r.str(); dll.find("foo_fake") == std::string::npos || dll.find("only") != std::string::npos) { w.u32(0); send(Msg::CommandList, h.id, w.data); break; }
                w.u32(4);
                put(w, TrackCommand{"00000000000000000000000000000001", "Measure & write", "Writes down how long tracks are.", {"Fake tools"}, true});
                put(w, TrackCommand{"00000000000000000000000000000002", "Seldom used", "", {"Tagging"}, false});
                put(w, TrackCommand{"00000000000000000000000000000003", "Crash", "", {"Fake tools", "More"}, true});
                put(w, TrackCommand{"00000000000000000000000000000004", "Pick", "", {"Fake tools"}, true, true});
                send(Msg::CommandList, h.id, w.data);
                break;
            case Msg::ListEntries: { // none for a single track
                r.str(); r.str();
                std::vector<TrackData> tracks(r.count(12));
                for (auto& t : tracks) get(r, t);
                r.end();
                std::vector<MenuEntry> all;
                if (tracks.size() > 1) all = {{"Unseen", MenuEntry::Hidden, {}}, {"A & B", MenuEntry::Checked | MenuEntry::Radio, {}}, {"", MenuEntry::Separator, {}}, {"Off", MenuEntry::Off, {}}, {"More", 0, {{std::to_string(tracks.size()) + " tracks", 0, {}}}}};
                put(w, all);
                send(Msg::EntryList, h.id, w.data);
                break;
            }
            case Msg::RunCommand: {
                r.str();
                const std::string which = r.str();
                job = {};
                job.id = h.id;
                job.tracks.resize(r.count(12));
                for (auto& t : job.tracks) get(r, t);
                MenuWay way;
                get(r, way);
                r.end();
                if (which.back() == '4') { std::string s = "chosen"; for (auto& step : way) s += " " + std::to_string(step.index) + " " + step.name; sendError(h.id, s); break; }
                if (which.back() == '3') abort();
                if (which.back() != '1') { sendError(h.id, "not for these tracks"); break; }
                job.next();
                break;
            }
            case Msg::Answer: { SourceAnswer a; get(r, a); r.end(); job.answered(a); break; }
            case Msg::TagsAnswered: r.u32(); noteInput("tags" + std::to_string(r.u32())); r.end(); break;
            case Msg::Film: r.end(); send(Msg::Ok, h.id, {}); break;
            case Msg::FilmFrom: noteInput("film" + std::to_string(r.u32())); pageWidth = r.u32(); pageHeight = r.u32(); filmFile = openFilm(r.str()); r.end(); send(Msg::Ok, h.id, {}); break;
            case Msg::FilmStep: { // each picture has the colour of its number, and every tenth is as the one before
                static double end = 0;
                FilmPicture p;
                p.number = r.u32();
                SoundData s;
                get(r, s);
                r.end();
                if (p.number == 1) end = 0; // the next video
                if (std::abs(s.from - end) > 1e-3) noteInput("gap");
                end = s.from;
                for (auto& c : s.chunks) end += double(c.frames()) / c.rate;
                if (s.now > end) noteInput("late");
                if (p.number == 20 && std::getenv("LUVAR_FAKE_FILM_ENDS")) return 3;
                p.width = pageWidth; p.height = pageHeight;
                if (p.number % 10) p.pixels.assign(size_t(pageWidth) * pageHeight * 4, uint8_t(p.number * 2));
                if (p.number % 2 && filmFile >= 0) { // those go into the file, the others are sent
                    p.place = p.number % kFilmPlaces + 1;
                    if (pwrite(filmFile, p.pixels.data(), p.pixels.size(), off_t((p.place - 1) * p.pixels.size())) != ssize_t(p.pixels.size())) return 4;
                    p.pixels.clear();
                }
                Writer out;
                put(out, p);
                send(Msg::FilmDrawn, 0, out.data);
                break;
            }
            case Msg::OpenVisual: // until it is raised or closed
                r.str(); noteInput("visual-" + r.str().substr(0, 4)); r.end();
                visualId = h.id;
                break;
            case Msg::ShowPanel: { // green; each piece of sound changes a corner
                r.str();
                const std::string id = r.str();
                const Bytes settings = r.blob();
                pageWidth = std::max(r.u32(), 1u); pageHeight = std::max(r.u32(), 1u);
                const std::string file = r.str();
                openPanel(file, r.u32());
                r.end();
                if (id != "0123456789abcdef0123456789abcdef") { sendError(h.id, "the component has no such visualisation"); break; }
                noteInput("panel" + (settings.empty() ? "" : std::to_string(settings[0])));
                panel = true;
                PlayerCommand c;
                c.kind = PlayerCommand::Selection;
                command(c);
                --commands; // this one does not count
                w.u32(50); w.u32(30);
                send(Msg::PageShown, h.id, w.data);
                picture(0, pageWidth, pageHeight, 0, 0, pageWidth, pageHeight, 0x00FF00);
                break;
            }
            case Msg::Sound: { // has no reply
                SoundData s;
                get(r, s);
                r.end();
                if (panel && !s.chunks.empty() && std::exchange(drawn, false)) picture(0, pageWidth, pageHeight, 0, 0, std::min(pageWidth, 5u), std::min(pageHeight, 5u), uint32_t(s.now * 1000) | 0xFF0000);
                static double end = -1; // whether anything is missing between two messages
                static bool noted = false;
                if (!s.chunks.empty()) {
                    if (end >= 0 && std::abs(s.from - end) > 1e-3) noteInput("gap");
                    end = s.from;
                    for (auto& c : s.chunks) end += double(c.frames()) / c.rate;
                    if (!std::exchange(noted, true)) noteInput("sound");
                }
                break;
            }
            case Msg::ListVersions:
                if (r.str().find("foo_fake") == std::string::npos) { w.u32(0); send(Msg::VersionList, h.id, w.data); break; }
                w.u32(2); w.str("Fake component"); w.str("1.2"); w.str("By <nobody>\nFree"); w.str("Fake extras"); w.str(""); w.str(""); send(Msg::VersionList, h.id, w.data); break;
            case Msg::OpenViewer:
                r.str(); r.str(); r.str(); r.end();
                viewerId = h.id;
                browse();
                break;
            case Msg::SetPlayer: { // has no reply
                PlayerState s;
                get(r, s);
                r.end();
                if (listening) heard(s);
                if (s.chooses) {
                    std::string what = "selected:";
                    for (auto& [i, t] : s.chosen) what += std::to_string(i) + t.path.substr(t.path.find_last_of("\\/") + 1) + (t.known ? "," : "?,");
                    noteInput(what);
                }
                if (!viewerId || !told(s) || std::exchange(renamed, key) == key) break;
                PlayerCommand c;
                c.kind = PlayerCommand::Rename; c.list = key; c.name = "Told";
                command(c);
                break;
            }
            case Msg::Listens:
                if (r.str().find("foo_fake") != std::string::npos) send(Msg::Ok, h.id, {}); else sendError(h.id, "no");
                break;
            case Msg::Listen: listening = true; send(Msg::Ok, h.id, {}); break;
            case Msg::ListFolder: { // two parts
                r.str();
                const std::string address = r.str();
                const uint32_t from = r.u32();
                if (address.rfind("fake://shelf", 0)) { w.u32(kEnd); w.u32(0); send(Msg::FolderList, h.id, w.data); break; }
                const char* down = std::getenv("LUVAR_FAKE_DOWN");
                if (down && access(down, F_OK) == 0) { sendError(h.id, "server is down"); break; }
                if (const char* many = std::getenv("LUVAR_FAKE_MANY")) { // as many as a large server has, with what one says of each
                    const uint32_t all = uint32_t(std::atoi(many)), end = std::min(all, from + 1000);
                    w.u32(all);
                    w.u32(end - from);
                    for (uint32_t i = from; i < end; ++i) {
                        put(w, oneOfMany(address, i));
                    }
                    send(Msg::FolderList, h.id, w.data);
                    break;
                }
                w.u32(3);
                w.u32(from ? 1 : 2);
                for (uint32_t i = from; i < (from ? 3u : 2u); ++i) {
                    TrackData t;
                    t.path = address + "/Artist/" + std::to_string(i + 1) + ".mp3";
                    t.known = true; t.length = 7; t.trackGain = -3; t.tags = {{"TITLE", "Song " + std::to_string(i + 1)}, {"ARTIST", "Afar"}, {"ALBUM", "Shelf"}};
                    put(w, t);
                }
                send(Msg::FolderList, h.id, w.data);
                break;
            }
            case Msg::FindArtwork: { // the picture in a file; for a song whose name has "late" only with the next request
                static uint32_t late = 0;
                r.str();
                const std::string address = r.str();
                r.end();
                if (late) { w.u32(0); send(Msg::Artwork, std::exchange(late, 0), w.data); w.data.clear(); }
                if (address.find("late") != std::string::npos) { late = h.id; break; }
                if (address.find("broken") != std::string::npos) { sendError(h.id, "server is down"); break; }
                Bytes picture;
                const char* name = std::getenv("LUVAR_FAKE_COVER");
                if (FILE* f = name && address.find("/Artist/") != std::string::npos ? std::fopen(name, "rb") : nullptr) {
                    for (int b; (b = std::fgetc(f)) != EOF;) picture.push_back(uint8_t(b));
                    std::fclose(f);
                }
                w.blob(picture);
                send(Msg::Artwork, h.id, w.data);
                break;
            }
            case Msg::Plays:
                r.str();
                if (r.str().rfind("fake://", 0) == 0) send(Msg::Ok, h.id, {}); else sendError(h.id, "not ours");
                break;
            case Msg::CloseWindow:
            case Msg::RaiseWindow:
                r.u32();
                if (Msg(h.type) == Msg::RaiseWindow) notePage(r.u32());
                r.end();
                if (const char* now = std::getenv("LUVAR_FAKE_DROP"); viewerId && now && access(now, F_OK) == 0) { // as if the user had dragged something out of it
                    PlayerCommand c;
                    c.kind = PlayerCommand::Dropped;
                    c.tracks.resize(1);
                    c.tracks[0].path = "fake://song?1";
                    c.tracks[0].known = true; c.tracks[0].length = 7; c.tracks[0].tags = {{"TITLE", "Dragged"}};
                    command(c);
                }
                if (visualId) { send(Msg::Ok, h.id, {}); send(Msg::Ok, std::exchange(visualId, 0), {}); break; }
                if (viewerId) { send(Msg::Ok, h.id, {}); send(Msg::Ok, std::exchange(viewerId, 0), {}); break; }
                if (!heldId) { sendError(h.id, "no settings are open"); break; }
                send(Msg::Ok, h.id, {});
                if (heldId) { w.u32(0); send(Msg::SettingsClosed, heldId, w.data); heldId = 0; }
                break;
            case Msg::OpenInput: {
                r.str();
                std::string file = r.str();
                uint32_t subsong = r.u32();
                r.u32(); r.end();
                if (file == "missing") { sendError(h.id, "Object not found"); break; }
                if (const char* early = std::getenv("LUVAR_FAKE_EARLY"); early && access(early, F_OK) == 0) { sendError(h.id, "not connected yet"); break; }
                const bool elsewhere = file.rfind("fake://elsewhere", 0) == 0, afar = file.rfind("fake://", 0) == 0;
                w.u32(elsewhere ? 0 : nextInput); w.u32(afar ? 1 : 3); w.u32(1); w.f64(file.find("slow.fake") != file.npos ? 60 : 2.5);
                for (double v : {-6.5, double(NAN), 0.5, double(NAN)}) w.f64(v);
                w.u32(1); w.str("codec"); w.str("Fake");
                w.u32(2); w.str("artist"); w.str("A"); w.str("artist"); w.str("B" + std::to_string(subsong));
                Input input;
                input.lengthy = file.find("long.fake") != file.npos;
                { const char* loud = std::getenv("LUVAR_FAKE_LOUD"); const double loudness = loud && access(loud, F_OK) == 0 ? 0.5 : 0.25; input.loudness = loudness; } // a setting, as of when it was opened
                input.readsLeft = input.lengthy || (afar && !elsewhere) ? 200 : 2; // long enough to look at while it plays
                input.slow = file.find("slow.fake") != file.npos;
                if (input.slow) input.readsLeft = 323; // 60 s of 8192 samples each
                if (!elsewhere) inputs[nextInput++] = input;
                w.str(elsewhere ? file.substr(16) : ""); w.str(file.find("http://") != file.npos ? "X-Key: abc\r\n" : "");
                send(Msg::InputOpened, h.id, w.data);
                break;
            }
            case Msg::ReadInput: {
                const auto input = inputs.find(r.u32());
                if (input == inputs.end()) { sendError(h.id, "no such open file"); break; }
                if (input->second.slow) std::this_thread::sleep_for(std::chrono::milliseconds(15));
                w.f64(0);
                w.chunks(input->second.readsLeft-- > 0 ? std::vector<Chunk>{{44100, 1, 4, std::vector<double>(r.u32(), input->second.loudness)}} : std::vector<Chunk>{});
                send(Msg::Audio, h.id, w.data);
                break;
            }
            case Msg::SeekInput: { Input& input = inputs[r.u32()]; input.readsLeft = input.slow ? std::max(0, 323 - int(r.f64() * 44100 / 8192)) : input.lengthy ? 200 : r.f64() < 1 ? 2 : 1; } send(Msg::Ok, h.id, {}); break;
            case Msg::CloseInput: inputs.erase(r.u32()); send(Msg::Ok, h.id, {}); break;
            case Msg::Quit: return 0;
            default: sendError(h.id, "unknown message");
            }
        } catch (const ProtocolError& e) { sendError(h.id, e.what()); }
    }
}
