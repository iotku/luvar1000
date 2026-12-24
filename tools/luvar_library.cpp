// Manages and searches the music library from the command line.
#include "library/library.h"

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
               "  search [-f FORMAT] QUERY   list matching tracks, such as: artist HAS bach SORT BY %date%\n"
               "  play QUERY                 print matching files for luvar-play, one per line\n", code ? stderr : stdout);
    return code;
}

void scan(library::Library& l) {
    const bool terminal = isatty(2);
    const auto r = l.scan(library::readTracks, [&](size_t done, size_t total) {
        if (terminal && (done % 20 == 0 || done == total)) std::fprintf(stderr, "\r%zu / %zu files", done, total);
    }, &g_stop);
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
            const std::string line = print((*tracks)[i]);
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
