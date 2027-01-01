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

// Windows that a component describes: a page, a tree and two texts. What the user does there is noted, but no password
class DescribedWindows {
    struct Page {
        std::string folder = "/tmp", server = "music.example", word = "secret", tags = "Rock\nJazz", number = "320", format = "1", selected;
        bool https = true, extra = false;
        std::string status = "Not connected";
        std::vector<std::pair<std::string, std::string>> rows{{"Kitchen", "10.0.0.2"}, {"Attic", "10.0.0.3"}, {"Garden", "10.0.0.4"}};
        std::vector<uint8_t> on{1, 0, 1};
        bool changes = false, dialog = false;
    };
    std::map<uint32_t, Page> pages_;
    std::map<uint32_t, bool> texts_; // whether it has times
    uint32_t next_ = 1, tree_ = 0, waiting_ = 0; // waiting_: rows that only come once they are asked for with the command "answer"
    int version_ = 0; // of the rows

    static void event(const ViewEvent& e) { Writer w; put(w, e); send(Msg::View, 0, w.data); }
    static ViewEvent about(uint32_t view, uint32_t kind, uint32_t number = 0) { ViewEvent e; e.view = view; e.kind = kind; e.number = number; return e; }
    static ViewControl control(uint32_t kind, const std::string& id, const std::string& label, const std::string& value = "", uint32_t flags = 0) {
        ViewControl c;
        c.kind = kind; c.id = id; c.label = label; c.value = value; c.flags = flags;
        return c;
    }
    void describe(uint32_t view) {
        const Page& p = pages_[view];
        ViewEvent e = about(view, ViewEvent::Controls);
        e.changes = p.changes;
        auto& all = e.controls;
        if (p.dialog) {
            all.push_back(control(2, "", "Name of the new playlist on the server. It is there at once, for everybody who uses it."));
            all.push_back(control(4, "server", "Name", p.server));
            all.push_back(control(8, "https", "Others can change it", p.https ? "1" : "0"));
            return event(e);
        }
        all.push_back(control(1, "", "Server"));
        all.push_back(control(4, "server", "Address", p.server));
        all.back().help = "Such as <b>music.example</b>";
        all.push_back(control(6, "word", "Password", p.word));
        all.push_back(control(8, "https", "Always use https", p.https ? "1" : "0"));
        all.push_back(control(10, "test", "Test connection"));
        all.push_back(control(3, "status", p.status, "", p.status == "Not connected" ? 2 : 2 | 32));
        if (p.extra) all.push_back(control(4, "extra", "One more", "new"));
        all.push_back(control(2, "", "How to set up a server", "https://example.org/help", 16));
        all.push_back(control(1, "", "Playback"));
        all.push_back(control(9, "format", "Format", p.format));
        all.back().options = {"Original", "Opus", "MP3"};
        all.push_back(control(7, "number", "Highest bitrate", p.number, p.format == "0" ? 1 : 0));
        all.back().least = 32; all.back().most = 510; all.back().step = 8; all.back().suffix = "kbit/s";
        all.push_back(control(5, "tags", "Genres to leave out", p.tags));
        all.push_back(control(2, "", "One on each line. Tracks of these are not in the library, but those in playlists are still played.", "", p.extra ? 32 : 0));
        all.push_back(control(12, "folder", "Downloads", p.folder));
        all.push_back(control(1, "others", p.https ? "Other servers" : "Other servers, without https", "", p.https ? 0 : 1));
        all.push_back(control(11, "table", "", p.selected, 4 | 8));
        all.back().options = {"Name", "Address"};
        for (auto& [name, address] : p.rows) { all.back().cells.push_back(name); all.back().cells.push_back(address); }
        all.back().checked = p.on;
        all.push_back(control(10, "add", "Add"));
        all.push_back(control(10, "remove", "Remove", "", p.selected.empty() ? 3 : 2));
        all.push_back(control(10, "dialog", "New playlist...", "", 2));
        event(e);
    }
    void lines(uint32_t view) {
        ViewEvent e = about(view, ViewEvent::Lines);
        e.title = "The Lighthouse";
        for (int i = 0; i < 60; ++i) {
            ViewLine l;
            if (texts_[view]) l.from = 2 + i * 2;
            l.text = i % 12 == 11 ? "" : "Line " + std::to_string(i + 1) + (i % 7 == 3 ? " goes on for quite a while, so that it does not fit into one row of a narrow panel" : " of the song");
            if (i % 12 == 4) l.below = "And what it means";
            e.lines.push_back(l);
        }
        event(e);
    }
    void rows(uint32_t view, uint32_t number, const std::string& below, const std::string& search) {
        ViewEvent e = about(view, ViewEvent::Rows, number);
        const auto add = [&](uint32_t flags, const std::string& id, const std::string& text, const std::string& detail = "", const std::string& picture = "") {
            if (search.empty() || text.find(search) != text.npos) e.rows.push_back({flags, id, text, detail, picture});
        };
        if (below.empty()) {
            if (version_ % 2) add(1, "fresh", "Fresh");
            add(search.empty() ? 1 : 1 | 32, "albums", "Albums", "30"); // what a search found is open from the start
            add(1, "many", "Many");
            add(1, "slow", "Slow");
            add(1, "broken", "Broken");
            add(2 | 16, "radio", "Radio");
            if (!search.empty()) add(2, "found", "Found " + search);
            if (version_ < 2) {
                ViewEvent said = about(view, ViewEvent::Status);
                said.title = search.empty() ? "5 sections" : "1 <found>";
                event(said);
            }
        } else if (below == "albums") {
            for (int i = 0; i < 30; ++i) if (i != 3 || version_ % 2 == 0) add(i == 7 ? 7 : 3, "album" + std::to_string(i), "Album " + std::to_string(i + 1), "Some Artist, " + std::to_string(1990 + i), "cover" + std::to_string(i));
        } else if (below.rfind("album", 0) == 0) {
            for (int i = 0; i < 9; ++i) add(2, below + "/" + std::to_string(i), std::to_string(i + 1) + ". A Song", "3:0" + std::to_string(i));
        } else if (below == "many") {
            const char* const set = std::getenv("LUVAR_FAKE_ROWS");
            for (int i = 0, n = set ? std::atoi(set) : 200000; i < n; ++i) add(2, "m" + std::to_string(i), "Track " + std::to_string(i), "3:00");
        } else if (below == "slow") { waiting_ = number; return; }
        else if (below == "broken") e.problem = "The server does not answer";
        event(e);
    }

public:
    static void list(uint32_t id, const std::string& component) {
        std::vector<Described> all;
        if (component.find("described") != component.npos && !component.ends_with(".dll")) // its version for Windows has pages as all others
            all = {{Described::Page, "a1", "Fake server", {"Tools", "Fake server"}}, {Described::Tree, "a2", "Fake browser", {}}, {Described::Text, "a3", "Fake lyrics", {}}, {Described::Text, "a4", "Fake biography", {}}};
        Writer w;
        w.u32(uint32_t(all.size()));
        for (auto& d : all) put(w, d);
        send(Msg::DescribedList, id, w.data);
    }
    void open(uint32_t id, const std::string& component, const std::string& which) {
        noteInput("open" + which + ":" + component);
        if (which != "a1" && which != "a2" && which != "a3" && which != "a4") return sendError(id, "there is no such window");
        const uint32_t view = next_++;
        if (which == "a1") { pages_[view]; describe(view); } // before the player knows the number
        Writer w;
        w.u32(view);
        send(Msg::ViewOpened, id, w.data);
        if (which == "a2") tree_ = view;
        if (which[1] > '2') { texts_[view] = which == "a3"; lines(view); }
    }
    void input(const ViewInput& i) {
        std::string ids;
        for (size_t k = 0; k < std::min<size_t>(i.ids.size(), 3); ++k) ids += (k ? "," : "") + i.ids[k];
        if (i.ids.size() > 3) ids += ",.." + std::to_string(i.ids.size());
        const auto number = [](uint32_t n) { return std::to_string(n); };
        if (i.kind == ViewInput::Close) { noteInput("close" + number(i.view)); pages_.erase(i.view); texts_.erase(i.view); return; }
        if (const auto at = pages_.find(i.view); at != pages_.end()) {
            Page& p = at->second;
            switch (i.kind) {
            case ViewInput::Changed:
                noteInput(i.id + "=" + (i.id == "word" ? "..." : i.text));
                if (i.text == "die") abort();
                if (i.id == "server") { p.server = i.text; std::this_thread::sleep_for(std::chrono::milliseconds(40)); } // so that answers come while more is typed
                if (i.id == "word") p.word = i.text;
                if (i.id == "tags") p.tags = i.text;
                if (i.id == "number") p.number = i.text;
                if (i.id == "folder") p.folder = i.text;
                if (i.id == "format") p.format = i.text;
                if (i.id == "https") p.https = i.text == "1";
                if (i.id == "table") p.selected = i.text;
                p.changes |= i.id != "table";
                break;
            case ViewInput::Pressed:
                noteInput("pressed-" + i.id);
                if (i.id == "test") { p.status = "The server does not know this password"; p.extra = !p.extra; }
                if (i.id == "add") { p.rows.insert(p.rows.begin(), {"New", "10.0.0.9"}); p.on.insert(p.on.begin(), 1); p.changes = true; }
                if (i.id == "dialog") {
                    const uint32_t view = kWorkerKeys + next_++;
                    Page d;
                    d.dialog = true;
                    d.server = "";
                    pages_[view] = d;
                    ViewEvent e = about(view, ViewEvent::Dialog);
                    e.title = "New playlist";
                    event(e);
                    describe(view);
                }
                break;
            case ViewInput::Checked: noteInput("checked-" + i.id + number(i.row) + ":" + number(i.column)); p.on.at(i.row) = uint8_t(i.column); p.changes = true; break;
            case ViewInput::Edited: noteInput("edited-" + i.id + number(i.row) + "," + number(i.column) + ":" + i.text); (i.column ? p.rows.at(i.row).second : p.rows.at(i.row).first) = i.text; p.changes = true; break;
            case ViewInput::Apply: {
                noteInput("applied-" + p.server);
                ViewEvent e = about(i.view, ViewEvent::Applied, i.number);
                if (p.server.empty()) e.problem = p.dialog ? "It needs a name" : "It needs an address";
                else p.changes = false;
                event(e);
                if (p.dialog && e.problem.empty()) { event(about(i.view, ViewEvent::Closed)); pages_.erase(at); return; }
                break;
            }
            case ViewInput::Reset: noteInput("defaults"); { const bool dialog = p.dialog; p = {}; p.dialog = dialog; p.changes = true; } break;
            default: noteInput("?");
            }
            return describe(i.view);
        }
        const bool text = texts_.count(i.view);
        switch (i.kind) {
        case ViewInput::Rows: noteInput("rows-" + i.id + (i.text.empty() ? "" : "?" + i.text)); rows(i.view, i.number, i.id, i.text); break;
        case ViewInput::GiveUp: noteInput(i.number == waiting_ ? "gaveup-slow" : "gaveup"); if (i.number == waiting_) waiting_ = 0; break;
        case ViewInput::Selected: noteInput("selected-" + ids); break;
        case ViewInput::Tracks: {
            noteInput("tracks-" + ids);
            ViewEvent e = about(i.view, ViewEvent::Tracks, i.number);
            if (i.ids.at(0) == "album1") std::this_thread::sleep_for(std::chrono::milliseconds(600));
            if (i.ids.at(0) == "album2") e.problem = "The server does not answer";
            else for (auto& id : i.ids) for (int k = 0; k < (id.rfind("album", 0) == 0 && id.find('/') == id.npos ? 9 : 1); ++k) {
                TrackData t;
                t.path = "fake://" + id + (k ? "/" + number(uint32_t(k)) : "");
                t.known = true; t.length = 7; t.tags = {{"TITLE", id + " " + number(uint32_t(k))}};
                e.tracks.push_back(t);
            }
            event(e);
            break;
        }
        case ViewInput::Picture: {
            noteInput("picture-" + i.id + "@" + number(i.row));
            ViewEvent e = about(i.view, ViewEvent::Picture, i.number);
            const char* name = std::getenv("LUVAR_FAKE_COVER");
            if (FILE* f = name && i.id != "cover1" ? std::fopen(name, "rb") : nullptr) {
                for (int b; (b = std::fgetc(f)) != EOF;) e.picture.push_back(uint8_t(b));
                std::fclose(f);
            }
            event(e);
            break;
        }
        case ViewInput::Menu: {
            noteInput("menu-" + ids);
            ViewEvent e = about(i.view, ViewEvent::Menu, i.number);
            if (text) e.menu = {{"other", "Other lyrics", 0, {}}};
            else e.menu = {{"star", "Star & keep", 0, {}}, {"", "", 4, {}}, {"", "Server", 0, {{"refresh", "Read again", 0, {}}, {"never", "Never", 1, {}}}}};
            event(e);
            break;
        }
        case ViewInput::Command: {
            noteInput("command-" + i.id + (ids.empty() ? "" : ":" + ids));
            if (i.id == "star") { ViewEvent e = about(i.view, ViewEvent::Status); e.title = "No star"; e.changes = true; event(e); }
            if (i.id == "refresh") { ++version_; event(about(i.view, ViewEvent::RowsChanged)); }
            if (i.id == "other") { texts_[i.view] = !texts_[i.view]; lines(i.view); }
            break;
        }
        default: noteInput("?");
        }
    }
};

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
    DescribedWindows described;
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
            {
                std::vector<std::vector<const char*>> all{{"Tools", "Fake", "More"}, {"Tools", "Fake"}, {"Media Library", "Fake"}, {"Advanced", "Tools", "Fake"}};
                if (r.str().find("described") != std::string::npos) all.insert(all.begin(), {"Tools", "Fake server"}); // as in its version for Linux
                w.u32(uint32_t(all.size()));
                for (auto& page : all) {
                    w.u32(uint32_t(page.size()));
                    for (auto* s : page) w.str(s);
                }
                send(Msg::SettingsList, h.id, w.data);
                break;
            }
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
            case Msg::ListMain:
            case Msg::RunMain: {
                static bool on = false;
                const std::string dll = r.str();
                if (Msg(h.type) == Msg::RunMain) {
                    const std::string which = r.str();
                    noteInput("main" + which.substr(31));
                    if (which.back() == '3') { PlayerCommand c; c.kind = PlayerCommand::Library; command(c); c.kind = PlayerCommand::Copy; c.name = "copied by a component"; command(c); commands -= 2; on = !on; } // which does not count
                    if (which.back() == '2') { sendError(h.id, "not now"); break; }
                    on = !on;
                }
                std::vector<MainCommand> all;
                if (dll.find("foo_fake") != std::string::npos && dll.find("only") == std::string::npos)
                    all = {{std::string(31, '0') + "1", "Fake switch...", "Turns it on and off.", on ? "Switch it off" : "Switch it on", {"Playback", "Fake tools"}, on ? uint32_t(MenuEntry::Checked) : 0},
                           {std::string(31, '0') + "2", "Save & close", "", "Save & close", {"File"}, 0},
                           {std::string(31, '0') + "3", "Fake for keys", "", "Fake for keys", {"Library"}, MenuEntry::Hidden},
                           {std::string(31, '0') + "4", "Fake window", "", "Fake window", {"View"}, 0}}; // which it has among its visualisations
                put(w, all);
                send(Msg::MainList, h.id, w.data);
                break;
            }
            case Msg::SetLibrary: {
                static size_t tracks = 0;
                LibraryPart p;
                get(r, p);
                r.end();
                tracks += p.tracks.size();
                if (p.last) noteInput("library" + std::to_string(std::exchange(tracks, 0)) + "-" + std::to_string(p.gone.size()));
                break;
            }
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
            case Msg::ListDescribed: DescribedWindows::list(h.id, r.str()); break;
            case Msg::OpenDescribed: { const std::string component = r.str(); described.open(h.id, component, r.str()); r.end(); break; }
            case Msg::ViewInput: { ViewInput i; get(r, i); r.end(); described.input(i); break; }
            case Msg::Quit: return 0;
            default: sendError(h.id, "unknown message");
            }
        } catch (const ProtocolError& e) { sendError(h.id, e.what()); }
    }
}
