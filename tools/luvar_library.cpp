// Manages and searches the music library from the command line.
#include "convert/gain_scan.h"
#include "convert/verify.h"
#include "core/text.h"
#include "library/file_operations.h"
#include "library/library.h"
#include "library/playlist_store.h"
#include "library/tag_file.h"
#include "library/watcher.h"

#include <memory>
#include <map>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <sstream>
#include <csignal>
#include <cstdio>
#include <ctime>
#include <unistd.h>

using namespace lv;

namespace {

std::atomic<bool> g_stop{false};

int usage(int code) {
    std::fputs("usage: luvar-library [--database FILE] COMMAND\n"
               "  add FOLDER...              add folders, then scan\n"
               "  remove FOLDER...           take folders out, then scan; files are never touched\n"
               "  folders                    list the folders\n"
               "  scan                       look for new, changed and deleted files\n"
               "  watch                      scan, then scan again whenever something changes, until Ctrl+C\n"
               "  search [-f FORMAT] QUERY   list matching tracks, such as: artist HAS bach SORT BY %date%\n"
               "  play QUERY                 print matching files for luvar-play, one per line\n"
               "  move [OPTIONS] FOLDER PATTERN QUERY   move and rename matching files, such as:\n"
               "       move ~/Music '%album artist%/%album%/%tracknumber%. %title%' 'genre IS jazz'\n"
               "  copy [OPTIONS] FOLDER PATTERN QUERY   the same, keeping the originals\n"
               "       Without --go these only show what would happen. --others takes covers and the\n"
               "       like along, --portable avoids characters Windows does not allow.\n"
               "  tags FILE...               show the tags in files\n"
               "  tag NAME=VALUE... FILE...  change them; repeat a name for several values, NAME= removes it\n"
               "  mp3-tags [KINDS] FILE...   put the tags of MP3 files into these forms, joined with +:\n"
               "       id3v1, id3v2.3, id3v2.4, ape. With files only, show which they have\n"
               "  pictures FILE...           the pictures in files: what each shows, its kind and size\n"
               "  picture WHAT IMAGE FILE... put this one into the files; none: remove it. WHAT is front, back, disc, artist, or all to remove all\n"
               "  replaygain [--album | --albums] [--true-peak] [--write] FILE...   measure the loudness; --album: all files\n"
               "       are one album, --albums: by their tags. --true-peak: also\n"
               "       finds peaks between the samples. --write saves it in the tags\n"
               "  verify FILE...             decode files and say which are damaged\n", code ? stderr : stdout);
    return code;
}

void scan(library::Library& l) {
    const bool terminal = isatty(2);
    const auto r = l.scan(library::readTracks, [&](size_t done, size_t total) {
        if (terminal && (done % 20 == 0 || done == total)) std::fprintf(stderr, "\r%zu / %zu files", done, total);
    }, &g_stop);
    if (r.failedBefore) std::fprintf(stderr, "%zu files could not be read before and have not changed\n", r.failedBefore);
    if (terminal) std::fputs("\r\033[K", stderr);
    for (auto& e : r.errors) std::fprintf(stderr, "skipped %s\n", e.c_str());
    std::printf("%s%zu added, %zu updated, %zu removed, %zu unchanged; %zu tracks\n", g_stop ? "stopped: " : "", r.added, r.updated, r.removed, r.unchanged, l.tracks()->size());
}

} // namespace

int main(int argc, char** argv) try {
    std::vector<std::string> a(argv + 1, argv + argc);
    std::string database, format = "%album artist% - [%album% - ][%tracknumber%. ][%track artist% - ]%title%[ '['%length%']']";
    if (a.size() > 1 && a[0] == "--database") { database = a[1]; a.erase(a.begin(), a.begin() + 2); }
    if (a.empty()) return usage(2);
    const std::string command = a[0];
    a.erase(a.begin());
    if (command == "-h" || command == "--help") return usage(0);
    if (command == "tags") {
        if (a.empty()) return usage(2);
        for (auto& f : a) {
            const auto tags = library::readTags(f);
            if (!tags) throw library::Error("cannot read tags of " + f);
            if (a.size() > 1) std::printf("%s\n", f.c_str());
            for (auto& [name, value] : *tags) std::printf("%s=%s\n", name.c_str(), value.c_str());
        }
        return 0;
    }
    if (command == "mp3-tags") {
        const std::pair<const char*, library::Mp3Tags> names[] = {{"id3v1", {library::kId3v1, 4}}, {"id3v2.3", {library::kId3v2, 3}}, {"id3v2.4", {library::kId3v2, 4}}, {"ape", {library::kApe, 4}}};
        library::Mp3Tags want;
        bool all = !a.empty();
        if (all) {
            std::istringstream list(a[0]);
            for (std::string part; std::getline(list, part, '+');) {
                const auto n = std::find_if(std::begin(names), std::end(names), [&](auto& x) { return part == x.first; });
                if (n == std::end(names)) { all = false; break; }
                want.kinds |= n->second.kinds;
                want.version = std::min(want.version, n->second.version);
            }
        }
        if (all) a.erase(a.begin());
        if (a.empty()) return usage(2);
        int failed = 0;
        for (auto& f : a) {
            try {
                if (all) { library::setMp3Tags(f, want); continue; }
                const auto has = library::mp3Tags(f);
                std::string text;
                for (auto& [name, t] : names) if ((has.kinds & t.kinds) && (t.kinds != library::kId3v2 || t.version == has.version)) text += (text.empty() ? "" : "+") + std::string(name);
                std::printf("%s\t%s\n", text.empty() ? "none" : text.c_str(), f.c_str());
            } catch (const std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); failed = 1; }
        }
        return failed;
    }
    if (command == "pictures" || command == "picture") {
        const std::map<std::string, int> kinds{{"front", library::kFront}, {"back", library::kBack}, {"disc", library::kDisc}, {"artist", library::kArtist}, {"all", -1}};
        const auto name = [&](int type) { for (auto& [n, k] : kinds) if (library::sameType(type, k)) return n; return std::to_string(type); };
        library::PictureChange change;
        if (command == "picture") {
            if (a.size() < 3 || !kinds.count(a[0]) || (a[0] == "all" && a[1] != "none")) return usage(2);
            change.type = kinds.at(a[0]);
            if (a[1] != "none") {
                std::ifstream in(a[1], std::ios::binary);
                auto bytes = std::make_shared<std::string>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                if (!in || bytes->empty()) { std::fprintf(stderr, "error: cannot read %s\n", a[1].c_str()); return 1; }
                change.bytes = bytes;
            }
            a.erase(a.begin(), a.begin() + 2);
        }
        if (a.empty()) return usage(2);
        int failed = 0;
        for (auto& f : a) {
            try {
                const auto now = library::readPictures(f);
                if (command == "picture") library::writePictures(f, library::changed(now, {change}));
                else for (auto& p : now) std::printf("%s\t%s\t%zu\t%s\n", name(p.type).c_str(), p.mime.c_str(), p.bytes.size(), f.c_str());
            } catch (const std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); failed = 1; }
        }
        return failed;
    }
    if (command == "replaygain") {
        auto albums = convert::Albums::None;
        bool truePeak = false;
        bool write = false;
        for (; !a.empty() && a[0].rfind("--", 0) == 0; a.erase(a.begin())) {
            if (a[0] == "--album") albums = convert::Albums::One;
            else if (a[0] == "--albums") albums = convert::Albums::ByTags;
            else if (a[0] == "--true-peak") truePeak = true;
            else if (a[0] == "--write") write = true;
            else return usage(2);
        }
        if (a.empty()) return usage(2);
        std::signal(SIGINT, [](int) { g_stop = true; });
        std::vector<core::Track> tracks;
        for (auto& f : a) for (auto& t : library::readTracks(f)) tracks.push_back(std::move(t));
        auto scanned = convert::planScan(tracks, albums);
        if (!convert::scanGain(scanned, audio::openNative, 0, truePeak, {}, &g_stop)) return 1;
        int failed = 0;
        for (auto& t : scanned) {
            try {
                if (!t.error.empty()) throw library::Error(t.error);
                std::printf("%s\n  track %s, peak %s", t.track.path.str().c_str(), convert::gainText(t.gain.trackGain).c_str(), convert::peakText(t.gain.trackPeak).c_str());
                if (!std::isnan(t.gain.albumGain)) std::printf("; album %s, peak %s", convert::gainText(t.gain.albumGain).c_str(), convert::peakText(t.gain.albumPeak).c_str());
                std::puts("");
                if (write) library::writeTags(t.track.path, convert::gainTags(t));
            } catch (const std::exception& e) { std::fprintf(stderr, "error: %s: %s\n", t.track.path.str().c_str(), e.what()); failed = 1; }
        }
        return failed;
    }
    if (command == "verify") {
        if (a.empty()) return usage(2);
        std::signal(SIGINT, [](int) { g_stop = true; });
        std::vector<core::Track> tracks;
        int failed = 0;
        for (auto& f : a) {
            try { for (auto& t : library::readTracks(f)) tracks.push_back(std::move(t)); }
            catch (const std::exception& e) { std::fprintf(stderr, "error: %s: %s\n", f.c_str(), e.what()); failed = 1; }
        }
        convert::decodeAll(tracks, audio::openNative, true, 0, [&](size_t, size_t, const convert::Decoded& d) {
            std::printf("%s: %s\n", d.track.path.str().c_str(), d.error.empty() ? "no errors found" : d.error.c_str());
            if (!d.error.empty()) failed = 1;
        }, &g_stop);
        return failed || g_stop;
    }
    if (command == "tag") {
        library::TagChanges changes;
        size_t i = 0;
        for (; i < a.size() && a[i] != "--"; ++i) {
            const size_t equals = a[i].find('=');
            if (equals == a[i].npos || equals == 0) break;
            auto& values = changes[core::lower(a[i].substr(0, equals))];
            if (equals + 1 < a[i].size()) values.push_back(a[i].substr(equals + 1));
        }
        if (i < a.size() && a[i] == "--") ++i;
        if (changes.empty() || i == a.size()) return usage(2);
        int failed = 0;
        for (; i < a.size(); ++i) {
            try { library::writeTags(a[i], changes); }
            catch (const std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); failed = 1; }
        }
        return failed;
    }
    std::signal(SIGINT, [](int) { g_stop = true; });
    library::Library l(database.empty() ? library::Library::defaultPath() : database);
    if (command == "add" || command == "remove") {
        if (a.empty()) return usage(2);
        for (auto& f : a) command == "add" ? l.addFolder(f) : l.removeFolder(f);
        scan(l);
    } else if (command == "folders") {
        for (auto& f : l.folders()) std::puts(f.c_str());
    } else if (command == "scan") {
        scan(l);
    } else if (command == "move" || command == "copy") {
        bool go = false, others = false, portable = false;
        for (; !a.empty() && a[0].rfind("--", 0) == 0; a.erase(a.begin())) {
            if (a[0] == "--go") go = true;
            else if (a[0] == "--others") others = true;
            else if (a[0] == "--portable") portable = true;
            else return usage(2);
        }
        if (a.size() < 3) return usage(2);
        std::string query;
        for (size_t i = 2; i < a.size(); ++i) query += (i > 2 ? " " : "") + a[i];
        const auto all = l.tracks();
        std::vector<core::Track> tracks;
        for (const size_t i : core::Query(query).select(*all, int64_t(time(nullptr)))) tracks.push_back((*all)[i]);
        const auto plan = library::planMoves(tracks, *l.sheets(), a[0], core::TitleFormat(a[1]), others, portable);
        size_t bad = 0;
        for (auto& m : plan) {
            if (m.problem.empty()) std::printf("%s\n  -> %s\n", m.from.c_str(), m.to.c_str());
            else { ++bad; std::fprintf(stderr, "not %s: %s\n", m.from.c_str(), m.problem.c_str()); }
        }
        if (!go) {
            std::printf("%zu files would be %s, %zu would not; %zu tracks match. Add --go to do it.\n", plan.size() - bad, command == "move" ? "moved" : "copied", bad, tracks.size());
            return bad > 0;
        }
        const auto r = library::runMoves(plan, command == "copy", l.folders(), {}, &g_stop);
        for (auto& e : r.errors) std::fprintf(stderr, "error: %s\n", e.c_str());
        if (command == "move" && !r.done.empty()) {
            l.moved(r.done);
            const std::string file = library::PlaylistStore::defaultPath();
            if (database.empty() && std::filesystem::exists(file)) {
                library::PlaylistStore store(file);
                core::Playlists lists;
                lists.load(store.load());
                lists.moved(r.done);
                store.save(lists.all());
            }
        }
        std::printf("%s%zu files %s\n", g_stop ? "stopped: " : "", r.done.size(), command == "move" ? "moved" : "copied");
        return bad || !r.errors.empty();
    } else if (command == "watch") {
        std::atomic<bool> changed{false};
        library::Watcher watcher(l.folders(), [&] { changed = true; }); // before the scan, so nothing falls between
        if (!watcher.complete()) std::fputs("too many folders to watch them all; raise fs.inotify.max_user_watches\n", stderr);
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        scan(l);
        while (!g_stop) {
            if (changed.exchange(false)) scan(l);
            else usleep(200000);
        }
    } else if (command == "search" || command == "play") {
        if (command == "play") format = "%path%";
        if (a.size() > 1 && a[0] == "-f") { format = a[1]; a.erase(a.begin(), a.begin() + 2); }
        std::string query;
        for (auto& w : a) query += (query.empty() ? "" : " ") + w;
        const auto tracks = l.tracks();
        const core::TitleFormat print(format);
        const auto found = core::Query(query).select(*tracks, int64_t(time(nullptr)));
        std::string last;
        for (const size_t i : found) {
            const core::Track& t = (*tracks)[i];
            const std::string line = command == "play" && !t.sheet().empty() ? t.sheet().str() : print(t);
            if (command == "play" && line == last) continue; // tracks of one cue sheet
            std::puts(line.c_str());
            last = line;
        }
        if (command == "search") std::fprintf(stderr, "%zu of %zu tracks\n", found.size(), tracks->size());
        return found.empty();
    } else {
        return usage(2);
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
