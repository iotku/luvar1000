#include "file_operations.h"
#include "audio/file_formats.h"
#include "core/file_names.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <random>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace lv::library {

namespace fs = std::filesystem;

namespace {

std::string parentOf(const std::string& path) { return fs::path(path).parent_path().string(); }
bool exists(const std::string& path) { struct stat s; return lstat(path.c_str(), &s) == 0; }

void syncFolder(const std::string& folder) {
    const int fd = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) { fsync(fd); close(fd); }
}

// 0 or an errno. Never replaces a file.
int renameNew(const std::string& from, const std::string& to) {
#ifdef RENAME_NOREPLACE
    if (renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) return 0;
    if (errno != EINVAL && errno != ENOSYS) return errno; // otherwise the file system cannot do it in one step
#endif
    if (exists(to)) return EEXIST;
    return rename(from.c_str(), to.c_str()) ? errno : 0;
}

std::string describe(const std::string& to, int error) {
    return error == EEXIST ? "already exists: " + to : "cannot write " + to + ": " + std::strerror(error);
}

void copyTo(const std::string& from, const std::string& to) {
    struct stat s{};
    if (stat(from.c_str(), &s)) throw Error("cannot open " + from + ": " + std::strerror(errno));
    const std::string temporary = makeTemporary(to, "copying");
    try {
        std::error_code error;
        fs::copy_file(from, temporary, fs::copy_options::overwrite_existing, error);
        if (error) throw Error("cannot copy " + from + ": " + error.message());
        const timespec times[2] = {s.st_atim, s.st_mtim}; // so that a scan does not read it again
        utimensat(AT_FDCWD, temporary.c_str(), times, 0);
        struct stat copied{};
        if (stat(temporary.c_str(), &copied) || copied.st_size != s.st_size) throw Error("the copy of " + from + " is incomplete");
        chmod(temporary.c_str(), s.st_mode & 07777);
        moveInto(temporary, to);
    } catch (...) {
        unlink(temporary.c_str());
        throw;
    }
}

} // namespace

std::string makeTemporary(const std::string& target, const char* kind) {
    const fs::path p(target);
    std::string extension = p.extension().string();
    // Not with mkstemps(), whose files are for the owner only. What they are for others is up to the umask, which cannot be read
    // without changing it for all threads
    std::random_device random;
    for (int i = 0; i < 100; ++i) {
        char some[17];
        std::snprintf(some, sizeof some, "%08x%08x", random(), random());
        const std::string name = (p.parent_path() / ("." + std::string(kind) + "-" + some + extension)).string();
        const int fd = open(name.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0666);
        if (fd >= 0) { close(fd); return name; }
        if (errno != EEXIST) break;
    }
    throw Error("cannot write in " + p.parent_path().string() + ": " + std::strerror(errno));
}

void moveInto(const std::string& temporary, const std::string& target, bool replace) {
    const int fd = open(temporary.c_str(), O_RDONLY | O_CLOEXEC);
    const bool stored = fd >= 0 && fsync(fd) == 0;
    const int why = errno;
    if (fd >= 0) close(fd);
    if (!stored) throw Error(describe(target, why));
    if (const int error = replace ? (rename(temporary.c_str(), target.c_str()) ? errno : 0) : renameNew(temporary, target)) throw Error(describe(target, error));
    syncFolder(parentOf(target));
}

std::vector<FileMove> planMoves(const std::vector<core::Track>& tracks, const Sheets& sheets, const std::string& folder,
                                const core::TitleFormat& pattern, bool others, bool portable, const core::TitleFormat* afar) {
    const std::string root = fs::absolute(folder).lexically_normal().string();
    std::vector<FileMove> plan;
    std::map<std::string, size_t> planned; // by path
    std::map<std::string, std::string> albums; // of the tracks on servers, by address
    for (auto& t : tracks) {
        FileMove m{t.path, "", ""};
        const bool away = isAddress(t.path);
        if (away) {
            for (auto& a : t.values("album")) albums[t.path] = a;
            for (auto& [name, value] : t.info) if (name == "codec") m.ending = audio::endingFor(std::string(value));
            if (!m.ending.empty()) m.ending.insert(0, 1, '.');
        }
        try {
            m.to = (fs::path(root) / (core::fileName(away && afar ? *afar : pattern, t, portable) + (away ? m.ending : fs::path(t.path).extension().string()))).lexically_normal().string();
        } catch (const std::exception& e) { m.problem = e.what(); }
        if (const auto sheet = sheets.find(t.path); sheet != sheets.end()) m.problem = "it belongs to " + sheet->second;
        const auto [at, first] = planned.emplace(t.path, plan.size());
        if (first) { plan.push_back(std::move(m)); continue; }
        FileMove& before = plan[at->second]; // several tracks in one file
        if (before.problem.empty()) before.problem = !m.problem.empty() ? m.problem : m.to != before.to ? "its tracks would get different names" : "";
    }
    if (others) {
        struct Folder { std::set<std::string> to; bool whole = true; };
        std::map<std::string, Folder> folders;
        for (auto& m : plan) {
            if (isAddress(m.from)) continue;
            Folder& f = folders[parentOf(m.from)];
            if (m.problem.empty()) f.to.insert(parentOf(m.to));
            else f.whole = false;
        }
        for (auto& [from, f] : folders) {
            if (!f.whole || f.to.size() != 1 || *f.to.begin() == from) continue;
            std::vector<FileMove> extra;
            std::error_code error;
            for (fs::directory_iterator i(from, error), end; !error && i != end; i.increment(error)) {
                const std::string path = i->path().string(), name = i->path().filename().string();
                std::error_code ignored;
                if (name[0] == '.' || !i->is_regular_file(ignored)) continue;
                if (isAudioFile(path)) f.whole &= planned.count(path) > 0;
                else extra.push_back({path, (fs::path(*f.to.begin()) / name).string(), ""});
            }
            if (f.whole && !error) plan.insert(plan.end(), extra.begin(), extra.end());
        }
    }
    std::erase_if(plan, [](auto& m) { return m.problem.empty() && m.from == m.to; });
    std::map<std::string, std::string> taken;
    std::map<std::string, std::map<std::string, std::string>> there; // by folder: music without its ending, and with it
    const auto sameButEnding = [&](const std::string& to) { // for tracks that may turn out to be of any kind
        const auto [at, fresh] = there.try_emplace(parentOf(to));
        std::error_code error;
        if (fresh) for (fs::directory_iterator i(at->first, error), end; !error && i != end; i.increment(error))
            if (const std::string path = i->path().string(); isAudioFile(path)) at->second.emplace(path.substr(0, path.size() - i->path().extension().string().size()), path);
        const auto found = at->second.find(to);
        return found == at->second.end() ? "" : found->second;
    };
    for (auto& m : plan) {
        if (!m.problem.empty()) continue;
        const auto [other, free] = taken.emplace(m.to, m.from);
        const std::string similar = isAddress(m.from) && m.ending.empty() ? sameButEnding(m.to) : "";
        if (!free) m.problem = "it would get the same name as " + other->second;
        else if (!isAddress(m.from) && !exists(m.from)) m.problem = "it is missing";
        else if (exists(m.to)) m.problem = "already exists: " + m.to;
        else if (!similar.empty()) m.problem = "already exists: " + similar;
        m.conflict = !free || exists(m.to) || !similar.empty();
    }
    // Covers, where all that goes to a folder is of one album.
    struct Album { std::string name, from; bool one = true; std::set<std::string> files; };
    std::map<std::string, Album> covers;
    for (auto& m : plan) {
        if (!m.problem.empty()) continue;
        Album& a = covers[parentOf(m.to)];
        a.files.insert(m.to);
        const auto album = albums.find(m.from);
        if (album == albums.end()) { if (isAddress(m.from) || isAudioFile(m.from)) a.one = false; continue; }
        if (a.from.empty()) { a.from = m.from; a.name = album->second; }
        a.one &= a.name == album->second;
    }
    for (auto& [where, a] : covers) {
        const std::string to = (fs::path(where) / "cover.jpg").string();
        if (!a.one || a.from.empty() || taken.count(to) || exists(to)) continue;
        std::error_code error;
        if (where == root || where + "/" == root) // which may have other music, that this would be the cover of as well
            for (fs::directory_iterator i(where, error), end; !error && i != end; i.increment(error))
                if (const std::string path = i->path().string(); isAudioFile(path) && !a.files.count(path)) a.one = false;
        if (a.one) plan.push_back({a.from, to, "", "", true});
    }
    return plan;
}

MoveResult runMoves(const std::vector<FileMove>& moves, bool copy, const std::vector<std::string>& keep, const std::function<void(size_t, size_t)>& progress, const std::atomic<bool>* cancel, const Fetch& fetch) {
    MoveResult result;
    std::set<std::string> left;
    size_t at = 0;
    for (auto& m : moves) {
        if (cancel && *cancel) break;
        ++at;
        if (!m.problem.empty()) continue;
        if (m.cover && std::none_of(moves.begin(), moves.end(), [&](auto& t) { // no track came, so there is nothing to be the cover of
                const auto done = result.done.find(t.from);
                return !t.cover && done != result.done.end() && parentOf(done->second) == parentOf(m.to);
            })) continue;
        try {
            std::error_code error;
            fs::create_directories(parentOf(m.to), error);
            if (error) throw Error("cannot create " + parentOf(m.to) + ": " + error.message());
            if (isAddress(m.from)) {
                if (!copy || !fetch) throw Error("it is on a server: " + m.from);
                const std::string temporary = makeTemporary(m.to, "copying");
                try {
                    const std::string ending = fetch(m, temporary);
                    const std::string to = ending.empty() || m.cover ? m.to : m.to.substr(0, m.to.size() - m.ending.size()) + "." + ending;
                    moveInto(temporary, to);
                    result.done[m.cover ? to : m.from] = to;
                } catch (...) {
                    unlink(temporary.c_str());
                    throw;
                }
                if (progress) progress(at, moves.size());
                continue;
            }
            const int failed = copy ? EXDEV : renameNew(m.from, m.to);
            if (failed && failed != EXDEV) throw Error(describe(m.to, failed));
            if (failed) copyTo(m.from, m.to);
            result.done[m.from] = m.to;
            if (failed && !copy && unlink(m.from.c_str())) throw Error("copied, but cannot remove " + m.from + ": " + std::strerror(errno));
            left.insert(parentOf(m.from));
        } catch (const std::exception& e) {
            if (cancel && *cancel) break;
            result.errors.push_back(isAddress(m.from) ? fs::path(m.to).filename().string() + ": " + e.what() : e.what());
        }
        if (progress) progress(at, moves.size());
    }
    if (!copy)
        for (std::string folder : left)
            while (std::none_of(keep.begin(), keep.end(), [&](auto& k) { return k == folder || k.rfind(folder + "/", 0) == 0; }) && rmdir(folder.c_str()) == 0) folder = parentOf(folder);
    return result;
}

} // namespace lv::library
