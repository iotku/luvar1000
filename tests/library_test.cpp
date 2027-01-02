#include "check.h"
#include "library/file_operations.h"
#include "library/library.h"
#include "library/playlist_store.h"
#include "library/watcher.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sys/stat.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>

using namespace lv;
using namespace lv::library;
namespace fs = std::filesystem;

// Files here hold "title|title|...", one track each, or "bad".
static std::atomic<int> g_reads{0};
static std::vector<core::Track> fake(const std::string& path) {
    ++g_reads;
    std::ifstream in(path);
    std::vector<core::Track> out;
    for (std::string title; std::getline(in, title, '|');) {
        if (title == "bad") throw std::runtime_error("cannot decode");
        core::Track t;
        t.path = path;
        t.setStart(double(out.size()));
        t.length = 1.5;
        t.tags = {{"title", title}, {"artist", "a"}, {"artist", "\xFF raw"}};
        t.info = {{"codec", "X"}};
        out.push_back(t);
    }
    return out;
}
static void put(const std::string& path, const std::string& text, time_t when = 1000) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path) << text;
    const timeval times[2] = {{when, 0}, {when, 0}};
    CHECK(utimes(path.c_str(), times) == 0);
}

// A folder that only a component knows
static void addresses() {
    Library l(":memory:");
    l.addFolder("Afar://box//");
    CHECK(l.folders() == std::vector<std::string>{"afar://box"});
    for (const char* bad : {"http://host/x", "HTTPS://host", "afar", "a/b://c"}) try { l.addFolder(bad); CHECK(false); } catch (const Error&) {}
    std::vector<core::Track> there(2);
    there[0].path = "afar://box/A/1";
    there[1].path = "afar://box/A/2.mp3";
    there[1].tags = core::Fields::List{{"title", "Two"}};
    there[1].length = 9;
    ScanOptions o;
    bool down = false;
    o.list = [&](const std::string& folder, const std::function<void(size_t)>&) { CHECK(folder == "afar://box"); if (down) throw Error("down"); return there; };
    const auto scan = [&] { return l.scan([](const std::string&) -> std::vector<core::Track> { CHECK(false); return {}; }, {}, nullptr, o); };
    CHECK(scan().added == 2 && l.tracks()->size() == 2 && l.tracks()->at(1).values("title")[0] == "Two" && l.tracks()->at(1).length == 9);
    CHECK(l.tracks()->at(1).size == -1 && l.tracks()->at(1).modified == 0);
    CHECK(scan().unchanged == 2);
    there[1].tags = core::Fields::List{{"title", "New"}};
    { const auto r = scan(); CHECK(r.updated == 1 && r.unchanged == 1 && l.tracks()->at(1).values("title")[0] == "New"); }
    down = true;
    { const auto r = scan(); CHECK(r.errors.size() == 1 && !r.removed && l.tracks()->size() == 2); }
    o.all = false;
    o.files = {"afar://box/A/1"}; // no file that could be missing
    CHECK(!scan().removed);
    o.all = true;
    down = false;
    const auto all = std::exchange(there, {});
    CHECK(!scan().removed && l.tracks()->size() == 2); // rather a problem there
    there = {all[1]};
    CHECK(scan().removed == 1 && l.tracks()->size() == 1);
    l.removeFolder("afar://box");
    CHECK(l.tracks()->empty() && scan().removed == 1);
}

// Streaming address folder scan via listEach
static void streamingAddresses() {
    Library l(":memory:");
    l.addFolder("afar://stream");
    const auto make = [](const std::string& path, uint32_t subsong, const std::string& title, double length) {
        core::Track t;
        t.path = path;
        t.setSubsong(subsong);
        t.length = length;
        t.tags = core::Fields::List{{"title", title}};
        t.info = core::Fields::List{{"codec", "FLAC"}};
        return t;
    };
    std::vector<core::Track> there{
        make("afar://stream/a/1.flac", 0, "One", 10),
        make("afar://stream/a/2.flac", 0, "Sub0", 3),
        make("afar://stream/a/2.flac", 1, "Sub1", 4),
        make("afar://stream/b/3.mp3", 0, "Three", 5),
    };
    int failMode = 0; // 0: ok, 1: throw immediately, 2: throw after emitting some tracks
    size_t sawLooking = 0;
    ScanOptions o;
    o.looking = [&](size_t n) { sawLooking = n; };
    o.listEach = [&](const std::string& folder, const std::function<void(core::Track&&)>& take, const std::function<void(size_t)>& looking) {
        CHECK(folder == "afar://stream");
        if (failMode == 1) throw Error("offline");
        take(make("afar://other/ignored.flac", 0, "Outside", 1)); // outside root
        size_t sent = 0;
        for (const auto& t : there) {
            take(core::Track(t));
            if (looking) looking(++sent);
            if (failMode == 2 && sent == 2) throw Error("dropped");
        }
    };
    const auto scan = [&] { return l.scan([](const std::string&) -> std::vector<core::Track> { CHECK(false); return {}; }, {}, nullptr, o); };

    // Initial add (including consecutive multi-subsong at same address path)
    {
        const auto r = scan();
        CHECK(r.added == 3 && !r.updated && !r.unchanged && !r.removed && sawLooking == 4);
        const auto all = l.tracks();
        CHECK(all->size() == 4 && all->at(0).values("title")[0] == "One");
        CHECK(all->at(1).path == "afar://stream/a/2.flac" && all->at(1).subsong() == 0 && all->at(1).values("title")[0] == "Sub0");
        CHECK(all->at(2).path == "afar://stream/a/2.flac" && all->at(2).subsong() == 1 && all->at(2).values("title")[0] == "Sub1" && all->at(2).length == 4);
        CHECK(all->at(3).size == -1 && all->at(3).modified == 0);
    }
    const int64_t added = l.tracks()->at(1).added;
    // Unchanged rescan
    { const auto r = scan(); CHECK(r.unchanged == 3 && !r.added && !r.updated && !r.removed); }
    // Update one subsong of the multi-subsong path
    there[2].tags = core::Fields::List{{"title", "Sub1b"}};
    {
        const auto r = scan();
        CHECK(r.updated == 1 && r.unchanged == 2 && !r.added && !r.removed);
        CHECK(l.tracks()->size() == 4 && l.tracks()->at(2).values("title")[0] == "Sub1b" && l.tracks()->at(1).added == added);
    }
    // Immediate exception and mid-stream exception preserve existing tracks
    failMode = 1;
    { const auto r = scan(); CHECK(r.errors.size() == 1 && !r.removed && l.tracks()->size() == 4); }
    failMode = 2;
    { const auto r = scan(); CHECK(r.errors.size() == 1 && !r.removed && l.tracks()->size() == 4); }
    failMode = 0;
    // Empty listing is treated as unreachable, preserving tracks
    const auto saved = std::exchange(there, {});
    { const auto r = scan(); CHECK(r.errors.empty() && !r.removed && l.tracks()->size() == 4); }
    // Removal of one path
    there = {saved[1], saved[2], saved[3]};
    { const auto r = scan(); CHECK(r.removed == 1 && r.unchanged == 2 && l.tracks()->size() == 3); }
    // Batching over 200 paths in a single streaming scan
    there.clear();
    for (int i = 0; i < 250; ++i) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "afar://stream/bulk/%03d.flac", i);
        there.push_back(make(buf, 0, "T" + std::to_string(i), 2));
    }
    { const auto r = scan(); CHECK(r.added == 250 && r.removed == 2 && l.tracks()->size() == 250); }
    { const auto r = scan(); CHECK(r.unchanged == 250 && !r.added && !r.updated && !r.removed); }
    there.resize(200);
    { const auto r = scan(); CHECK(r.unchanged == 200 && r.removed == 50 && l.tracks()->size() == 200); }
}

static void checkFileNumbers() {
    const auto make = [](const char* path) { core::Track t; t.path = path; return t; };
    CHECK(fileNumbers({}).empty() && countFiles({}) == 0);
    CHECK(fileNumbers({make("a")}) == std::vector<uint32_t>{0} && countFiles({make("a")}) == 1);
    CHECK((fileNumbers({make("a"), make("b"), make("c")}) == std::vector<uint32_t>{0, 1, 2}));
    CHECK((fileNumbers({make("a"), make("a"), make("b"), make("c"), make("c"), make("c"), make("d")}) == std::vector<uint32_t>{0, 0, 1, 2, 2, 2, 3}));
    CHECK(countFiles({make("a"), make("a"), make("b"), make("c"), make("c"), make("c"), make("d")}) == 4);
    // Unsorted inputs fall back to hash map and match exact first-seen numbering
    CHECK((fileNumbers({make("a"), make("c"), make("c"), make("b"), make("a"), make("d"), make("b")}) == std::vector<uint32_t>{0, 1, 1, 2, 0, 3, 2}));
    CHECK(countFiles({make("a"), make("c"), make("c"), make("b"), make("a"), make("d"), make("b")}) == 4);
    CHECK((fileNumbers({make("c"), make("b"), make("a"), make("b"), make("c")}) == std::vector<uint32_t>{0, 1, 2, 1, 0}));
    CHECK((fileNumbers({make("b"), make("b"), make("a"), make("b")}) == std::vector<uint32_t>{0, 0, 1, 0}));
}

int main() {
    addresses();
    streamingAddresses();
    checkFileNumbers();
    char dir[] = "/tmp/luvar-library-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string root = fs::canonical(dir), music = root + "/music", drive = root + "/drive", db = root + "/data/library.db";
    put(music + "/a.flac", "One");
    put(music + "/deep/er/b.MP3", "Two|Three");
    put(music + "/cover.jpg", "x");
    put(music + "/.hidden/c.flac", "Hidden");
    put(music + "/broken.ogg", "bad");
    put(drive + "/d.wav", "Drive");
    fs::create_directory_symlink(music, music + "/deep/loop");

    {
        Library l(db);
        CHECK_THROWS(l.addFolder(root + "/none"), Error);
        l.addFolder(music + "/");
        l.addFolder(music);
        l.addFolder(drive);
        CHECK((l.folders() == std::vector<std::string>{drive, music}));
        size_t last = 0;
        auto r = l.scan(fake, [&](size_t done, size_t total) { CHECK(done == ++last && total == 4); });
        CHECK(r.added == 3 && r.errors.size() == 1 && r.errors[0].find("broken.ogg: cannot decode") != std::string::npos && last == 4);
        const auto t = l.tracks();
        CHECK(t->size() == 4 && (*t)[2].path == music + "/deep/er/b.MP3" && (*t)[3].start() == 1 && (*t)[3].length == 1.5 && (*t)[3].modified == 1000);
        CHECK((*t)[3].values("artist") == (std::vector<std::string>{"a", "\xFF raw"}) && *(*t)[0].information("codec") == "X" && (*t)[0].added > 0);
        CHECK(core::Query("title IS three").select(*t, 0) == std::vector<size_t>{3});
    }
    const int before = g_reads;
    Library l(db); // everything is still there
    CHECK(l.tracks()->size() == 4 && l.folders().size() == 2);
    const int64_t added = l.tracks()->at(1).added;
    auto r = l.scan(fake);
    CHECK(r.unchanged == 3 && r.added + r.updated + r.removed == 0 && r.failedBefore == 1 && g_reads == before); // nor is the broken file tried again

    const auto old = l.tracks();
    put(music + "/a.flac", "Uno", 2000);
    put(music + "/new.flac", "New");
    fs::remove(music + "/deep/er/b.MP3");
    fs::rename(drive, root + "/unplugged");
    r = l.scan(fake);
    CHECK(r.updated == 1 && r.added == 1 && r.removed == 1);
    auto t = l.tracks();
    CHECK(t->size() == 3 && t->at(0).path == drive + "/d.wav"); // a missing drive is not a deletion
    fs::create_directories(drive); // nor is an empty mount point
    CHECK(l.scan(fake).removed == 0 && l.tracks()->size() == 3);
    CHECK(t->at(1).values("title")[0] == "Uno" && t->at(1).added == added && old->at(1).values("title")[0] == "One");

    l.removeFolder(drive);
    CHECK_THROWS(l.removeFolder(drive), Error);
    CHECK(l.tracks()->size() == 2 && t->size() == 3); // at once, before any scan
    CHECK(Library(db).tracks()->size() == 2);
    l.addFolder(drive); // added again before that, they come back without being read
    const int readsSoFar = g_reads;
    put(drive + "/d.wav", "x");
    { const auto again = l.scan(fake); CHECK(l.tracks()->size() == 3 && (again.returned || g_reads > readsSoFar)); }
    l.removeFolder(drive);
    l.removeFolder(music);
    CHECK(l.tracks()->empty());
    l.addFolder(music);
    r = l.scan(fake);
    CHECK(r.unchanged == 2 && !r.added && r.returned && r.removed == 1 && l.tracks()->size() == 2);

    for (int i = 0; i < 1000; ++i) put(music + "/many/" + std::to_string(i) + ".flac", "M" + std::to_string(i));
    std::atomic<bool> cancel{false};
    std::atomic<int> begun{0};
    r = l.scan([&](const std::string& path) { if (++begun == 500) cancel = true; return fake(path); }, {}, &cancel);
    const size_t kept = r.added;
    CHECK(kept >= 500 && kept < 520 && l.tracks()->size() == kept + 2);
    const int readsBefore = g_reads;
    r = l.scan(fake);
    CHECK(r.added == 1000 - kept && size_t(g_reads - readsBefore) == r.added && l.tracks()->size() == 1002); // nothing twice

    { // Even a few slow files are kept, but not that one failed while stopping
        Library s(":memory:");
        for (int i = 0; i < 40; ++i) put(root + "/slow/" + std::to_string(i) + ".flac", "S");
        s.addFolder(root + "/slow");
        std::atomic<bool> stop{false};
        std::atomic<int> count{0};
        const Reader slow = [&](const std::string& path) {
            const int n = ++count; // not stop itself, which may change while one of the first 19 gets here
            if (n == 20) stop = true;
            if (n >= 20) throw std::runtime_error("stopped");
            return fake(path);
        };
        const auto first = s.scan(slow, {}, &stop);
        CHECK(first.added == 19 && first.errors.empty() && s.tracks()->size() == 19);
        const auto second = s.scan(fake);
        CHECK(second.added == 21 && second.unchanged == 19 && second.failedBefore == 0);
    }

    std::ofstream(root + "/junk.db") << std::string(5000, 'x');
    CHECK_THROWS(Library(root + "/junk.db"), Error);
    CHECK(isAudioFile("x.FLAC") && !isAudioFile("flac") && !isAudioFile("a.txt"));

    { // a sheet's tracks name the audio file, and go when the sheet does
        put(root + "/s/disc.cue", "One|Two");
        put(root + "/s/disc.flac", "Whole");
        Library s(":memory:");
        s.addFolder(root + "/s");
        const Reader reader = [&](const std::string& path) {
            auto out = fake(path);
            if (path.back() == 'e') for (auto& t : out) { t.setSheet(path); t.path = root + "/s/disc.flac"; t.size = 77; t.modified = 88; }
            return out;
        };
        CHECK(s.scan(reader).added == 2 && s.tracks()->size() == 2); // without the whole file
        const core::Track t = s.tracks()->at(1);
        CHECK(t.path == root + "/s/disc.flac" && t.sheet() == root + "/s/disc.cue" && t.size == 77 && t.modified == 88);
        CHECK(s.scan(reader).unchanged == 2);
        for (auto& [from, to] : {std::pair{"/s/disc.flac", "/s/other.flac"}, std::pair{"/s/other.flac", "/s/disc.flac"}}) { // the file, but not its sheet
            s.moved({{root + from, root + to}, {root + "/none", root + "/s/none"}});
            CHECK(s.tracks()->size() == 2 && s.tracks()->at(0).path == root + to && s.tracks()->at(1).path == root + to && s.tracks()->at(1).sheet() == root + "/s/disc.cue");
        }
        fs::remove(root + "/s/disc.cue");
        CHECK(s.scan(reader).removed == 1 && s.tracks()->size() == 1 && s.tracks()->at(0).sheet().empty()); // which is back now
    }
    { // which entries show the same music twice
        const auto make = [](const char* path, const char* sheet) { core::Track t; t.path = path; t.setSheet(sheet); return t; };
        const auto doubles = [](const std::vector<core::Track>& all) {
            std::vector<const core::Track*> each;
            for (auto& t : all) each.push_back(&t);
            std::string out;
            for (const bool d : findDoubles(each)) out += d ? 'x' : '.';
            return out;
        };
        CHECK(doubles({make("a", ""), make("b", ""), make("b", "")}) == "...");
        CHECK(doubles({make("a", "s"), make("a", "s"), make("a", ""), make("b", "")}) == "..x.");
        CHECK(doubles({make("a", "s"), make("b", "s"), make("a", ""), make("b", "")}) == "xx.."); // one file for each track
        CHECK(doubles({make("a", "s"), make("b", "s")}) == ".."); // whose files are elsewhere
        CHECK(doubles({make("a", "1"), make("a", "1"), make("a", "2"), make("a", "2"), make("a", "2"), make("a", "")}) == "xx...x");
    }
    { // files that cannot be read
        const std::string f = root + "/failing", sheet = f + "/x.cue";
        put(f + "/bad.flac", "bad");
        put(sheet, "bad");
        put(f + "/good.flac", "Good");
        const timeval old[2] = {{5000, 0}, {5000, 0}};
        CHECK(utimes(f.c_str(), old) == 0);
        Library s(":memory:");
        s.addFolder(f);
        ScanOptions o;
        std::string readers = "1";
        o.readers = [&](const std::string&) { return readers; };
        const auto reads = [&](const ScanOptions& options) { const int before = g_reads; const auto r = s.scan(fake, {}, nullptr, options); return std::pair{g_reads - before, r}; };
        CHECK(reads(o).second.errors.size() == 2);
        CHECK(reads(o).first == 0 && reads(o).second.failedBefore == 2);
        readers = "2"; // something new can read files
        CHECK(reads(o).first == 2 && reads(o).first == 0);
        const timeval later[2] = {{6000, 0}, {6000, 0}};
        CHECK(utimes(f.c_str(), later) == 0); // what the sheet names may have arrived
        CHECK(reads(o).first == 1 && reads(o).first == 0);
        put(f + "/bad.flac", "Better", 7000);
        CHECK(utimes(f.c_str(), later) == 0);
        CHECK(reads(o).second.added == 1 && s.tracks()->size() == 2);
        put(f + "/bad.flac", "bad", time(nullptr)); // perhaps still being written
        CHECK(reads(o).second.removed == 1 && reads(o).first == 1);
        if (geteuid()) { // a share that goes away while scanning takes nothing with it
            put(f + "/good.flac", "Changed", 8000);
            CHECK(chmod((f + "/good.flac").c_str(), 0) == 0);
            const Reader closed = [](const std::string& path) -> std::vector<core::Track> { throw std::runtime_error("no connection to " + path); };
            CHECK(s.scan(closed, {}, nullptr, o).removed == 0 && s.tracks()->size() == 1);
            CHECK(chmod((f + "/good.flac").c_str(), 0644) == 0);
            CHECK(reads(o).second.updated == 1);
        }
    }
    { // only a part
        const std::string p = root + "/parts";
        put(p + "/a/1.flac", "1");
        put(p + "/b/2.flac", "2");
        Library s(root + "/parts.db", false);
        s.addFolder(p + "/a");
        s.addFolder(p + "/b");
        ScanOptions o;
        o.all = false;
        o.folders = {p + "/b"};
        CHECK(s.scan(fake, {}, nullptr, o).added == 1 && s.tracks()->size() == 1);
        s.scan(fake);
        fs::remove(p + "/a/1.flac");
        put(p + "/b/2.flac", "Two", 3000);
        put(p + "/b/3.flac", "3");
        o.folders = {};
        o.files = {p + "/b/2.flac", root + "/neighbour.flac"};
        auto r = s.scan(fake, {}, nullptr, o);
        CHECK(r.updated == 1 && r.added + r.removed == 0 && s.tracks()->size() == 2);
        r = s.scan(fake, {}, nullptr, o); // again, as another change in the same second would not show
        CHECK(r.updated == 1 && r.unchanged == 0);
        o.files = {p + "/a/1.flac"};
        CHECK(s.scan(fake, {}, nullptr, o).removed == 1);
        s.removeFolder(p + "/b"); // goes with any scan
        o.files = {};
        CHECK(s.scan(fake, {}, nullptr, o).removed == 1 && s.tracks()->empty());
        Library later(root + "/parts.db", false);
        CHECK(later.folders().size() == 1 && later.tracks()->empty());
    }
    {
        const std::string mounts = "/dev/sda1 / ext4 rw 0 0\nnas:/m /mnt/my\\040music nfs4 rw 0 0\n//nas/x /mnt/smb cifs rw 0 0\ngvfsd-fuse /run/user/1000/gvfs fuse.gvfsd-fuse rw 0 0\n"
                                   "/dev/sdb1 /mnt/smb/local ext4 rw 0 0\nmergerfs /pool fuse.mergerfs rw 0 0\n";
        for (auto* yes : {"/mnt/my music", "/mnt/my music/a", "/mnt/smb/b", "/run/user/1000/gvfs/smb-share:server=nas,share=x/y"}) CHECK(onNetwork(yes, mounts));
        for (auto* no : {"/home/me/Music", "/mnt/smbx", "/mnt/smb/local/a", "/pool/music"}) CHECK(!onNetwork(no, mounts));
        CHECK(!onNetwork(root));
    }
    { // only some kinds of files
        const std::string p = root + "/types";
        put(p + "/a.flac", "A");
        put(p + "/b.OGG", "B");
        put(p + "/c.mp3", "C");
        Library s(root + "/types.db");
        s.addFolder(p);
        const auto names = [&] { std::string all; for (auto& t : *s.tracks()) all += t.path.str().substr(p.size() + 1, 1); return all; };
        s.scan(fake);
        CHECK(names() == "abc");
        s.setTypes("", " *.ogg ; mp3");
        s.load();
        CHECK(names() == "a"); // at once, before any scan
        CHECK(s.scan(fake).removed == 2 && names() == "a");
        s.setTypes("*.OGG;b*;a.flac", "?.flac");
        CHECK(s.scan(fake).added == 1 && names() == "b");
        put(p + "/d.ogg", "D");
        put(p + "/d.mp3", "D");
        lv::library::ScanOptions o;
        o.all = false;
        o.files = {p + "/d.ogg", p + "/d.mp3"};
        CHECK(s.scan(fake, {}, nullptr, o).added == 1 && names() == "bd");
        s.setTypes("*", "");
        CHECK(s.scan(fake).added == 3 && s.tracks()->size() == 5);
    }
    { // a database of the first version
        const std::string old = root + "/old.db";
        sqlite3* raw = nullptr;
        CHECK(sqlite3_open(old.c_str(), &raw) == SQLITE_OK);
        CHECK(sqlite3_exec(raw, "CREATE TABLE folders (path BLOB PRIMARY KEY) WITHOUT ROWID;"
                                "CREATE TABLE tracks (path BLOB, number INTEGER, subsong INTEGER, start REAL, finish REAL, length REAL,"
                                " size INTEGER, modified INTEGER, added INTEGER, tags BLOB, info BLOB, PRIMARY KEY (path, number)) WITHOUT ROWID;"
                                "INSERT INTO folders VALUES (CAST('/' AS BLOB));"
                                "INSERT INTO tracks VALUES (CAST('/a.flac' AS BLOB), 0, 0, 0, 0, 5, 6, 7, 8, x'', x''); PRAGMA user_version = 1", nullptr, nullptr, nullptr) == SQLITE_OK);
        sqlite3_close(raw);
        for (int i = 0; i < 2; ++i) CHECK(Library(old).tracks()->at(0).added == 8);
        CHECK(sqlite3_open(old.c_str(), &raw) == SQLITE_OK && sqlite3_exec(raw, "PRAGMA user_version = 99", nullptr, nullptr, nullptr) == SQLITE_OK);
        sqlite3_close(raw);
        CHECK_THROWS(Library{old}, Error);
    }
    { // moving and copying
        const std::string m = root + "/moving";
        put(m + "/in/one/1.flac", "One");
        put(m + "/in/one/2.flac", "Two");
        put(m + "/in/one/cover.jpg", "cover");
        put(m + "/in/two/3.flac", "Three");
        put(m + "/in/two/4.flac", "Four");
        put(m + "/in/two/notes.txt", "notes");
        put(m + "/in/two/twin.flac", "One");
        put(m + "/in/cue/c.flac", "Five|Six");
        put(m + "/in/sheet/s.flac", "Seven");
        put(m + "/in/sheet/s.cue", "Eight");
        put(m + "/out/A/Three.flac", "in the way");
        Library l2(m + "/l.db");
        l2.addFolder(m);
        l2.scan([&](const std::string& path) {
            auto out = fake(path);
            if (path.ends_with(".cue")) for (auto& t : out) { t.setSheet(path); t.path = m + "/in/sheet/s.flac"; }
            for (auto& t : out) t.tags = {{"title", t.values("title")[0]}, {"artist", "A"}};
            return out;
        });
        const auto all = l2.tracks();
        const int64_t added = all->at(0).added;
        std::vector<core::Track> tracks;
        for (auto& t : *all) if (t.path.str().find("/in/") != std::string::npos) tracks.push_back(t);
        const auto plan = planMoves(tracks, *l2.sheets(), m + "/out", core::TitleFormat("%artist%/%title%"), true);
        std::map<std::string, FileMove> by;
        for (auto& p : plan) by[fs::path(p.from).filename()] = p;
        CHECK(by["1.flac"].problem.empty() && by["1.flac"].to == m + "/out/A/One.flac" && by["cover.jpg"].to == m + "/out/A/cover.jpg" && by["cover.jpg"].problem.empty());
        CHECK(by["3.flac"].problem.find("already exists") == 0 && by["twin.flac"].problem.find("same name") != std::string::npos);
        CHECK(by["c.flac"].problem.find("different names") != std::string::npos && by["s.flac"].problem.find("s.cue") != std::string::npos);
        CHECK(fs::exists(m + "/in/one/1.flac")); // so far only a plan

        const auto one = [](std::string from, std::string to, bool copy, std::string keep = "") {
            std::vector<FileMove> moves(1);
            moves[0].from = std::move(from);
            moves[0].to = std::move(to);
            return runMoves(moves, copy, {keep});
        };
        const auto copied = one(m + "/in/one/1.flac", m + "/copy/1.flac", true);
        CHECK(copied.done.size() == 1 && fs::exists(m + "/in/one/1.flac") && fs::last_write_time(m + "/copy/1.flac") == fs::last_write_time(m + "/in/one/1.flac"));
        const auto r = runMoves(plan, false, {m});
        CHECK(r.errors.empty() && r.done.count(m + "/in/one/1.flac") && fs::exists(m + "/out/A/One.flac") && fs::exists(m + "/out/A/cover.jpg"));
        CHECK(!fs::exists(m + "/in/one") && fs::exists(m + "/in/two/3.flac") && fs::exists(m + "/in"));
        std::string content;
        std::getline(std::ifstream(m + "/out/A/Three.flac"), content);
        CHECK(content == "in the way");
        l2.moved(r.done);
        const auto now = l2.tracks();
        CHECK(now->size() == all->size() && std::any_of(now->begin(), now->end(), [&](auto& t) { return t.path == m + "/out/A/One.flac" && t.added == added; }));
        const int reads = g_reads;
        fs::remove_all(m + "/copy");
        l2.scan(fake);
        CHECK(g_reads == reads); // nothing had to be read again

        // Never over a file that turned up after planning, nor out of kept folders.
        put(m + "/last/x.flac", "x");
        put(m + "/new/y.flac", "y");
        CHECK(one(m + "/last/x.flac", m + "/new/y.flac", false).errors.size() == 1);
        CHECK(one(m + "/last/x.flac", m + "/new/y.flac", true).errors.size() == 1 && std::distance(fs::directory_iterator(m + "/new"), {}) == 1);
        CHECK(one(m + "/last/x.flac", m + "/new/x.flac", false, m + "/last").done.size() == 1 && fs::exists(m + "/last"));

        core::Playlists p(1);
        const auto list = p.create("P");
        core::Track x;
        x.path = "/old";
        p.insert(list, 0, {std::make_shared<const core::Track>(x)});
        p.enqueue(list, 0);
        p.erase(list, {0});
        p.moved({{"/old", "/new"}});
        CHECK(p.undo(list) && p.find(list)->items[0].track->path == "/new" && p.queue()[0].track->path == "/new");
    }
    { // watching
        const std::string w = root + "/watched";
        fs::create_directories(w + "/sub");
        std::atomic<int> changes{0};
        Watcher watcher({w, root + "/later"}, [&] { ++changes; }, 60);
        CHECK(watcher.complete());
        const auto noticed = [&](bool wanted) {
            for (int i = 0; i < (wanted ? 300 : 30) && !changes; ++i) usleep(10000);
            usleep(100000); // one report for one burst
            const int n = changes.exchange(0);
            if (n > 2) return false;
            return wanted == (n > 0);
        };
        put(w + "/a.flac", "A");
        CHECK(noticed(true));
        put(w + "/notes.txt", "x");
        put(w + "/.hidden.flac", "x");
        put(root + "/neighbour/x.flac", "x");
        CHECK(noticed(false));
        put(w + "/sub/new/deep/b.flac", "B");
        CHECK(noticed(true));
        put(w + "/sub/new/deep/c.flac", "C");
        CHECK(noticed(true));
        fs::rename(w + "/sub/new", w + "/sub/moved");
        CHECK(noticed(true));
        put(w + "/sub/moved/deep/d.flac", "D");
        CHECK(noticed(true));
        fs::remove(w + "/a.flac");
        CHECK(noticed(true));
        fs::create_directories(root + "/later");
        CHECK(noticed(true));
        put(root + "/later/e.flac", "E");
        CHECK(noticed(true));
    }
    { // playlists come back as they were
        const std::string file = root + "/data/playlists.db";
        core::Playlists p(1);
        core::Track x;
        x.path = "/x.flac"; x.setSheet("/x.cue"); x.setSubsong(2); x.setStart(1.25); x.setEnd(9); x.length = 7.75; x.size = 5; x.modified = 6; x.added = 7;
        x.tags = {{"title", "\xFF"}, {"title", "b"}};
        x.info = {{"codec", "X"}};
        const auto a = p.create("A"), b = p.create("B"), c = p.create("C");
        p.insert(a, 0, std::vector(3, std::make_shared<const core::Track>(x)));
        p.insert(b, 0, {std::make_shared<const core::Track>(x)});
        p.setQuery(c, "ALL", true);
        {
            PlaylistStore s(file);
            CHECK(s.load().empty());
            s.save(p.all());
            p.erase(a, {0});
            p.remove(b);
            p.move(c, 0);
            s.save(p.all());
        }
        PlaylistStore s(file);
        const auto got = s.load();
        CHECK(got.size() == 2 && got[0].name == "C" && got[0].query == "ALL" && got[0].keepSorted && got[1].name == "A" && got[1].items.size() == 2);
        CHECK(got[1].items[0].id == p.find(a)->items[0].id);
        const core::Track& y = *got[1].items[1].track;
        CHECK(y.path == x.path && y.sheet() == x.sheet() && y.subsong() == 2 && y.start() == 1.25 && y.end() == 9 && y.length == 7.75 && y.size == 5 && y.modified == 6 && y.added == 7 && y.tags == x.tags && y.info == x.info);
        core::Playlists q(1);
        q.load(got);
        CHECK(q.create("new") > got[1].items[1].id); // no id is given twice
        s.save(q.all());
        CHECK(s.load().size() == 3);
    }
    { // A track that is in several playlists is there once, unless something about it differs or it was not read yet
        core::Track one, unread;
        one.path = "fake://server/a.flac";
        one.tags = {{"title", "A"}, {"artist", "Someone"}};
        one.info = {{"codec", "FLAC"}};
        core::Track other = one, part = one;
        other.tags = {{"title", "B"}, {"artist", "Someone"}};
        part.length = 3;
        unread.path = "/new.flac";
        const auto ref = [](const core::Track& t) { return std::make_shared<const core::Track>(t); };
        core::Playlists p(1);
        const auto a = p.create("A"), b = p.create("B");
        p.insert(a, 0, {ref(one), ref(unread), ref(other)});
        p.insert(b, 0, {ref(part), ref(other), ref(unread), ref(one)});
        PlaylistStore s(root + "/shared.db");
        s.save(p.all());
        const auto got = s.load();
        const auto &x = got[0].items, &y = got[1].items;
        CHECK(x.size() == 3 && y.size() == 4 && x[0].track == y[3].track && x[2].track == y[1].track && x[0].id != y[3].id);
        CHECK(x[1].track != y[2].track && y[0].track != x[0].track && y[0].track->length == 3 && x[2].track->values("title")[0] == "B" && x[0].track->tags == one.tags);
    }
    { // Many at once: each is another one, and as the umask wants it, which stays as it is
        const std::string folder = root + "/temporary";
        fs::create_directories(folder);
        const mode_t before = umask(027);
        std::vector<std::vector<std::string>> made(8);
        std::vector<std::thread> threads;
        for (auto& m : made) threads.emplace_back([&] { for (int i = 0; i < 300; ++i) m.push_back(makeTemporary(folder + "/a.flac", "test")); });
        for (auto& t : threads) t.join();
        CHECK(umask(before) == 027);
        std::set<std::string> names;
        bool right = true;
        for (auto& m : made) for (auto& name : m) {
            struct stat about{};
            right = right && !stat(name.c_str(), &about) && (about.st_mode & 0777) == 0640 && fs::path(name).extension() == ".flac";
            names.insert(name);
        }
        CHECK(right && names.size() == 2400);
    }
    fs::remove_all(root);
}
