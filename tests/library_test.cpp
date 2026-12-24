#include "check.h"
#include "library/library.h"
#include "library/playlist_store.h"

#include <cstring>
#include <fstream>
#include <sys/stat.h>
#include <sys/time.h>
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
        t.start = double(out.size());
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

int main() {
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
        CHECK(t->size() == 4 && (*t)[2].path == music + "/deep/er/b.MP3" && (*t)[3].start == 1 && (*t)[3].length == 1.5 && (*t)[3].modified == 1000);
        CHECK((*t)[3].values("artist") == (std::vector<std::string>{"a", "\xFF raw"}) && *(*t)[0].information("codec") == "X" && (*t)[0].added > 0);
        CHECK(core::Query("title IS three").select(*t, 0) == std::vector<size_t>{3});
    }
    const int before = g_reads;
    Library l(db); // everything is still there
    CHECK(l.tracks()->size() == 4 && l.folders().size() == 2);
    const int64_t added = l.tracks()->at(1).added;
    auto r = l.scan(fake);
    CHECK(r.unchanged == 3 && r.added + r.updated + r.removed == 0 && g_reads == before + 1); // only the broken file again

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
    CHECK(l.scan(fake).removed == 1 && l.tracks()->size() == 2);

    for (int i = 0; i < 1000; ++i) put(music + "/many/" + std::to_string(i) + ".flac", "M" + std::to_string(i));
    std::atomic<bool> cancel{false};
    r = l.scan(fake, [&](size_t done, size_t) { if (done == 500) cancel = true; }, &cancel);
    CHECK(r.added == 399 && l.tracks()->size() == 401); // whole batches only, the broken file among them
    r = l.scan(fake);
    CHECK(r.added == 601 && l.tracks()->size() == 1002);

    std::ofstream(root + "/junk.db") << std::string(5000, 'x');
    CHECK_THROWS(Library(root + "/junk.db"), Error);
    CHECK(isAudioFile("x.FLAC") && !isAudioFile("flac") && !isAudioFile("a.txt"));

    { // playlists come back as they were
        const std::string file = root + "/data/playlists.db";
        core::Playlists p(1);
        core::Track x;
        x.path = "/x.flac"; x.subsong = 2; x.start = 1.25; x.end = 9; x.length = 7.75; x.size = 5; x.modified = 6; x.added = 7;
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
        CHECK(y.path == x.path && y.subsong == 2 && y.start == 1.25 && y.end == 9 && y.length == 7.75 && y.size == 5 && y.modified == 6 && y.added == 7 && y.tags == x.tags && y.info == x.info);
        core::Playlists q(1);
        q.load(got);
        CHECK(q.create("new") > got[1].items[1].id); // no id is given twice
        s.save(q.all());
        CHECK(s.load().size() == 3);
    }
    fs::remove_all(root);
}
