#include "library.h"
#include "audio/file_formats.h"
#include "core/text.h"
#include "database.h"
#include "registry.h"

#include <unordered_map>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <string_view>
#include <utility>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace lv::library {
namespace {

namespace fs = std::filesystem;
using core::Track;

constexpr int kVersion = 3;

bool inside(std::string_view path, std::string_view folder) {
    return path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 && (folder.back() == '/' || path[folder.size()] == '/');
}

// folder: when something was last added to its folder, or removed. A .cue file may fail for want of its audio file.
struct Stamp { int64_t modified = 0, size = 0, folder = 0; };
bool same(const Stamp& a, const Stamp& b) { return a.modified == b.modified && a.size == b.size; }
bool isSheet(const std::string& path) { return path.size() > 4 && core::lower(path.substr(path.size() - 4)) == ".cue"; }

// Changes with anything that is known of a track, for those that have no date. before: of others at the same path
int64_t contents(const Track& t, int64_t before) {
    uint64_t h = uint64_t(before) ^ 14695981039346656037u;
    for (const std::string& part : {t.tags.pack(), t.info.pack(), std::to_string(t.length)}) for (const char c : part) h = (h ^ uint8_t(c)) * 1099511628211u;
    return int64_t(h);
}

// Finds the audio files in folders. Several at a time, as on a network nearly all of it is waiting.
class Walk {
    struct Root { std::string path; bool complete = true, any = false; };
    std::vector<Root> roots_;
    std::vector<std::pair<std::string, size_t>> pending_; // folders, and which root they are in
    std::set<std::pair<dev_t, ino_t>> visited_;           // links may lead back
    size_t busy_ = 0;
    std::mutex mutex_;
    std::condition_variable changed_;
    const std::atomic<bool>* cancel_;
    const std::function<void(size_t)>& looking_;

    void failed(size_t root, const std::string& path, const std::string& why) { // with mutex_ locked
        roots_[root].complete = false;
        errors.push_back(path + ": " + why);
    }
    void look(const std::string& at, size_t root) {
        struct stat s{};
        if (stat(at.c_str(), &s)) { const std::string why = std::strerror(errno); std::lock_guard lock(mutex_); return failed(root, at, why); }
        { std::lock_guard lock(mutex_); if (!visited_.emplace(s.st_dev, s.st_ino).second) return; }
        const int64_t changed = s.st_mtime;
        std::vector<std::pair<std::string, Stamp>> found;
        std::vector<std::string> folders, problems;
        std::error_code error;
        bool any = false;
        for (fs::directory_iterator i(at, error), end; !error && i != end && !(cancel_ && *cancel_); i.increment(error)) {
            const std::string path = i->path().string();
            any = true;
            if (i->path().filename().string()[0] == '.') continue;
            std::error_code ignored;
            if (!isAudioFile(path)) { if (i->is_directory(ignored)) folders.push_back(path); continue; } // the list itself tells
            if (stat(path.c_str(), &s)) {
                if (errno != ENOENT) problems.push_back(path + ": " + std::strerror(errno));
                continue; // otherwise a link to nothing
            }
            if (S_ISDIR(s.st_mode)) folders.push_back(path);
            else if (S_ISREG(s.st_mode)) found.emplace_back(path, Stamp{int64_t(s.st_mtime), int64_t(s.st_size), changed});
        }
        size_t count;
        {
            std::lock_guard lock(mutex_);
            roots_[root].any |= any;
            if (error) failed(root, at, error.message());
            if (!problems.empty()) roots_[root].complete = false;
            errors.insert(errors.end(), problems.begin(), problems.end());
            for (auto& f : folders) pending_.emplace_back(std::move(f), root);
            for (auto& f : found) files.insert(std::move(f));
            count = files.size();
        }
        if (looking_ && !found.empty()) looking_(count);
    }
    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            changed_.wait(lock, [&] { return !pending_.empty() || !busy_; });
            if (pending_.empty() || (cancel_ && *cancel_)) { pending_.clear(); changed_.notify_all(); return; }
            const auto [at, root] = std::move(pending_.back());
            pending_.pop_back();
            ++busy_;
            lock.unlock();
            std::string problem;
            try { look(at, root); } catch (const std::exception& e) { problem = e.what(); }
            lock.lock();
            if (!problem.empty()) failed(root, at, problem);
            --busy_;
            changed_.notify_all();
        }
    }

public:
    std::map<std::string, Stamp> files;
    std::vector<std::string> errors;

    Walk(const std::vector<std::string>& roots, const std::atomic<bool>* cancel, const std::function<void(size_t)>& looking) : cancel_(cancel), looking_(looking) {
        for (auto& r : roots) { pending_.emplace_back(r, roots_.size()); roots_.push_back({r}); }
        std::vector<std::thread> threads;
        if (!roots.empty()) for (int i = 0; i < 8; ++i) threads.emplace_back([this] { run(); });
        for (auto& t : threads) t.join();
        std::sort(errors.begin(), errors.end());
    }
    // Those of which something could not be read, or which are missing or empty, as when a drive is not
    // mounted: nothing in them is taken for deleted.
    std::vector<std::string> doubtful() const {
        std::vector<std::string> out;
        for (auto& r : roots_) if (!r.complete || !r.any) out.push_back(r.path);
        return out;
    }
};

} // namespace

static std::shared_mutex g_moreMutex;
static std::set<std::string> g_more;
void setMoreAudioFiles(std::vector<std::string> extensions) {
    std::unique_lock lock(g_moreMutex);
    g_more = {extensions.begin(), extensions.end()};
}
static const std::set<std::string>& nativeExtensions() {
    static const std::set<std::string> known = [] {
        std::set<std::string> all{"cue"};
        for (auto& f : audio::ffmpegFormats()) all.insert(f.extensions.begin(), f.extensions.end());
        for (auto& e : native::decoderExtensions()) all.insert(e);
        return all;
    }();
    return known;
}
std::vector<std::string> audioExtensions() {
    auto all = nativeExtensions();
    std::shared_lock lock(g_moreMutex);
    all.insert(g_more.begin(), g_more.end());
    return {all.begin(), all.end()};
}
bool isNativeAudioFile(const std::string& path) {
    const size_t dot = path.rfind('.');
    return dot != path.npos && nativeExtensions().count(core::lower(path.substr(dot + 1)));
}
bool isAudioFile(const std::string& path) {
    if (isNativeAudioFile(path)) return true;
    const size_t dot = path.rfind('.');
    if (dot == path.npos) return false;
    std::shared_lock lock(g_moreMutex);
    return g_more.count(core::lower(path.substr(dot + 1)));
}

std::string Library::defaultPath() {
    const char* data = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    if (!(data && *data == '/') && !home) throw Error("neither XDG_DATA_HOME nor HOME is set");
    return (data && *data == '/' ? std::string(data) : std::string(home) + "/.local/share") + "/" APP_NAME "/library.db";
}

Library::Library(const std::string& path, bool load)
    : db_(openDatabase(path, kVersion,
                       "CREATE TABLE folders (path BLOB PRIMARY KEY) WITHOUT ROWID;"
                       "CREATE TABLE tracks (path BLOB, number INTEGER, subsong INTEGER, start REAL, finish REAL, length REAL,"
                       " size INTEGER, modified INTEGER, added INTEGER, tags BLOB, info BLOB, audio BLOB, audio_size INTEGER, audio_modified INTEGER, PRIMARY KEY (path, number)) WITHOUT ROWID;"
                       "CREATE TABLE failed (path BLOB PRIMARY KEY, size INTEGER, modified INTEGER, folder INTEGER, readers BLOB) WITHOUT ROWID;",
                       // path is the file a scan finds; audio is set if that is a .cue file. Version 1 ran
                       // several values of a tag together, so its files are read again.
                       {"ALTER TABLE tracks ADD COLUMN audio BLOB; ALTER TABLE tracks ADD COLUMN audio_size INTEGER;"
                        "ALTER TABLE tracks ADD COLUMN audio_modified INTEGER; UPDATE tracks SET modified = 0",
                        "CREATE TABLE failed (path BLOB PRIMARY KEY, size INTEGER, modified INTEGER, folder INTEGER, readers BLOB) WITHOUT ROWID;"})) {
    try { readFolders(); if (load) read(); }
    catch (...) { sqlite3_close(db_); throw; }
}
Library::~Library() { sqlite3_close(db_); }

// Whether a name fits a pattern with * and ?. Both in lower case.
static bool fits(std::string_view name, std::string_view pattern) {
    size_t n = 0, p = 0, star = pattern.npos, from = 0;
    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == '*') { star = p++; from = n; }
        else if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == name[n])) { ++p; ++n; }
        else if (star != pattern.npos) { p = star + 1; n = ++from; }
        else return false;
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}
bool Library::Types::allow(const std::string& path) const {
    if (restrict.empty() && exclude.empty()) return true;
    const std::string name = core::lower(path.substr(path.rfind('/') + 1));
    const auto any = [&](auto& patterns) { return std::any_of(patterns.begin(), patterns.end(), [&](auto& p) { return fits(name, p); }); };
    return (restrict.empty() || any(restrict)) && !any(exclude);
}
void Library::setTypes(const std::string& restrict, const std::string& exclude) {
    const auto patterns = [](const std::string& text) {
        std::vector<std::string> out;
        std::istringstream in(core::lower(text));
        for (std::string p; std::getline(in, p, ';');) {
            p.erase(0, std::min(p.size(), p.find_first_not_of(" \t")));
            p.erase(p.find_last_not_of(" \t") + 1);
            if (p.empty()) continue;
            if (p.find_first_of("*?") == p.npos) p = p.find('.') == p.npos ? "*." + p : p[0] == '.' ? "*" + p : p; // cue, .cue
            out.push_back(p);
        }
        return out;
    };
    Types t{patterns(restrict), patterns(exclude)};
    std::lock_guard lock(mutex_);
    types_ = std::move(t);
}

void Library::load() { std::lock_guard lock(database_); read(); }

void Library::read() {
    auto all = std::make_shared<std::vector<Track>>();
    { Statement count(db_, "SELECT count(*) FROM tracks"); if (count.step()) all->reserve(size_t(count.integer(0))); }
    core::Packer packer;
    const auto roots = folders();
    const Types wanted = types();
    auto sheets = std::make_shared<Sheets>();
    bool hidden = false;
    bool anySheet = false;
    {
        Statement s(db_, "SELECT path, subsong, start, finish, length, size, modified, added, tags, info, audio, audio_size, audio_modified FROM tracks ORDER BY path, number");
        while (s.step()) {
            const std::string file = s.text(0);
            if (std::none_of(roots.begin(), roots.end(), [&](auto& f) { return inside(file, f); })) { hidden = true; continue; }
            if (!wanted.allow(file)) { // which audio files a sheet names matters all the same, to those who move them
                if (const std::string audio = s.text(10); !audio.empty()) sheets->emplace(audio, file);
                else hidden = true;
                continue;
            }
            Track t;
            t.path = packer.path(file);
            t.setSubsong(uint32_t(s.integer(1)));
            t.setStart(s.real(2));
            t.setEnd(s.real(3));
            t.length = s.real(4);
            t.size = s.integer(5);
            t.modified = s.integer(6);
            t.added = s.integer(7);
            t.tags = packer.fields(s.text(8));
            t.info = packer.fields(s.text(9));
            if (const std::string audio = s.text(10); !audio.empty()) {
                t.setSheet(std::exchange(t.path, packer.path(audio)));
                t.size = s.integer(11);
                t.modified = s.integer(12);
                anySheet = true;
            } else if (isAddress(file)) { // what a scan compares is no size or date there
                t.size = s.integer(11);
                t.modified = s.integer(12);
            }
            all->push_back(std::move(t));
        }
    }
    // The database keeps them, so that a file is there again when its sheet goes
    if (anySheet) {
        std::vector<const Track*> each;
        each.reserve(all->size());
        for (auto& t : *all) each.push_back(&t);
        const auto doubles = findDoubles(each);
        for (auto* t : each) if (!t->sheet().empty()) sheets->emplace(t->path, t->sheet());
        size_t kept = 0;
        for (size_t i = 0; i < all->size(); ++i) if (!doubles[i]) { if (kept != i) (*all)[kept] = std::move((*all)[i]); ++kept; }
        all->resize(kept);
    }
    if (all->capacity() > all->size() + 1024) all->shrink_to_fit();
    sqlite3_db_release_memory(db_);
    std::lock_guard lock(mutex_);
    tracks_ = std::move(all);
    sheets_ = std::move(sheets);
    hidden_ = hidden;
}

void Library::readFolders() {
    std::vector<std::string> out;
    Statement s(db_, "SELECT path FROM folders ORDER BY path");
    while (s.step()) out.push_back(s.text(0));
    std::lock_guard lock(mutex_);
    folders_ = std::move(out);
}

std::shared_ptr<const std::vector<Track>> Library::tracks() const { std::lock_guard lock(mutex_); return tracks_; }

std::shared_ptr<const Sheets> Library::sheets() const { std::lock_guard lock(mutex_); return sheets_; }

std::vector<std::string> Library::folders() const { std::lock_guard lock(mutex_); return folders_; }

bool isAddress(const std::string& folder) {
    const size_t end = folder.find("://");
    if (end == 0 || end == folder.npos || folder.find('/') < end) return false;
    const std::string scheme = core::lower(folder.substr(0, end));
    return scheme != "http" && scheme != "https";
}

static std::string normal(const std::string& path) {
    if (isAddress(path)) {
        std::string p = path;
        while (p.back() == '/' && p.size() > p.find("://") + 3) p.pop_back();
        return p;
    }
    std::string p = fs::absolute(path).lexically_normal().string();
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    return p;
}

void Library::addFolder(const std::string& path) {
    const std::string folder = normal(core::normalAddress(path));
    if (!isAddress(folder) && !fs::is_directory(folder)) throw Error(folder + " is not a folder");
    std::lock_guard lock(database_);
    Statement(db_, "INSERT OR IGNORE INTO folders VALUES (?)").run(folder);
    readFolders();
}

void Library::removeFolder(const std::string& path) {
    std::lock_guard lock(database_);
    Statement(db_, "DELETE FROM folders WHERE path = ?").run(normal(path));
    if (!sqlite3_changes(db_)) throw Error(normal(path) + " is not in the library");
    readFolders();
    // Reading the database again would take too long here
    const auto roots = folders();
    const auto before = tracks();
    auto left = std::make_shared<std::vector<Track>>();
    left->reserve(before->size());
    for (auto& t : *before) {
        const std::string file = (t.sheet().empty() ? t.path : t.sheet()).str();
        if (std::any_of(roots.begin(), roots.end(), [&](auto& f) { return inside(file, f); })) left->push_back(t);
    }
    std::lock_guard now(mutex_);
    hidden_ |= left->size() < before->size();
    tracks_ = std::move(left);
}

bool isReadable(const std::string& path) {
    const int f = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (f < 0) return false;
    char byte;
    const bool good = ::read(f, &byte, 1) >= 0;
    close(f);
    return good;
}

bool onNetwork(const std::string& path, const std::string& mounts) {
    static const std::set<std::string> kinds = {"nfs", "nfs4", "cifs", "smb3", "smbfs", "ncpfs", "afs", "ceph", "9p", "davfs", "fuse.gvfsd-fuse", "fuse.kio-fuse",
                                                "fuse.sshfs", "fuse.rclone", "fuse.glusterfs", "fuse.curlftpfs", "fuse.s3fs", "fuse.smbnetfs", "fuse.cephfs", "fuse.davfs2"};
    std::istringstream lines(mounts);
    size_t longest = 0;
    bool network = false;
    for (std::string line; std::getline(lines, line);) {
        std::istringstream fields(line);
        std::string device, raw, at, kind;
        fields >> device >> raw >> kind;
        for (size_t i = 0; i < raw.size(); ++i) { // spaces and the like are written as \040
            if (raw[i] == '\\' && i + 3 < raw.size()) { at += char((raw[i + 1] - '0') * 64 + (raw[i + 2] - '0') * 8 + (raw[i + 3] - '0')); i += 3; }
            else at += raw[i];
        }
        if (at.empty() || at.size() < longest || !(path == at || inside(path, at))) continue;
        longest = at.size(); // the last of several at one place is on top
        network = kinds.count(kind);
    }
    return network;
}
bool onNetwork(const std::string& path) {
    std::error_code error;
    const fs::path real = fs::weakly_canonical(path, error);
    std::ostringstream mounts;
    mounts << std::ifstream("/proc/self/mounts").rdbuf();
    return onNetwork(error ? path : real.string(), mounts.str());
}

ScanResult Library::scan(const Reader& reader, const std::function<void(size_t, size_t)>& progress, const std::atomic<bool>* cancel, const ScanOptions& options) {
    std::lock_guard one(scanning_);
    const auto stopped = [cancel] { return cancel && *cancel; };
    const auto within = [](std::string_view path, const std::vector<std::string>& in) { return std::any_of(in.begin(), in.end(), [&](auto& f) { return inside(path, f); }); };
    const auto readBy = [&](const std::string& path) { return options.readers ? options.readers(path) : std::string(); };
    ScanResult result;
    const auto roots = folders();
    std::vector<std::string> looked = roots; // where files that are not found are gone
    if (!options.all) std::erase_if(looked, [&](auto& r) { return std::find(options.folders.begin(), options.folders.end(), r) == options.folders.end(); });
    std::vector<std::string> local, addresses;
    for (auto& r : looked) (isAddress(r) ? addresses : local).push_back(r);
    Walk walk(local, cancel, options.looking);
    result.errors = std::move(walk.errors);
    auto unreadable = walk.doubtful(); // folders whose tracks must stay
    std::map<std::string, Stamp>& found = walk.files;

    const Types types = this->types();
    const auto wanted = [&](const std::string& path) { return types.allow(path) || isSheet(path); }; // sheets are only hidden, see read()
    std::set<std::string, std::less<>> named(options.files.begin(), options.files.end()); // changed twice in a second, they may look the same

    struct KnownEntry {
        uint64_t offset = 0;
        uint32_t size = 0;
        bool seen = false;
        int64_t modified = 0, fileSize = 0, added = 0;
    };
    std::vector<char> knownPaths;
    std::vector<KnownEntry> known;
    const auto pathOf = [&](const KnownEntry& e) -> std::string_view { return {knownPaths.data() + e.offset, e.size}; };
    struct Failed { Stamp stamp; std::string readers; };
    std::map<std::string, Failed> failed;
    {
        std::lock_guard lock(database_);
        { Statement count(db_, "SELECT count(*) FROM tracks WHERE number = 0"); if (count.step()) known.reserve(size_t(count.integer(0))); }
        Statement s(db_, "SELECT path, modified, size, added FROM tracks WHERE number = 0 ORDER BY path");
        bool sorted = true;
        while (s.step()) {
            const std::string path = s.text(0);
            if (!known.empty() && pathOf(known.back()) > path) sorted = false;
            const uint64_t offset = knownPaths.size();
            knownPaths.insert(knownPaths.end(), path.begin(), path.end());
            known.push_back({offset, uint32_t(path.size()), false, s.integer(1), s.integer(2), s.integer(3)});
        }
        if (!sorted) std::sort(known.begin(), known.end(), [&](const KnownEntry& a, const KnownEntry& b) { return pathOf(a) < pathOf(b); });
        Statement f(db_, "SELECT path, modified, size, folder, readers FROM failed");
        while (f.step()) failed.emplace(f.text(0), Failed{{f.integer(1), f.integer(2), f.integer(3)}, f.text(4)});
    }
    const auto findKnown = [&](std::string_view path) -> KnownEntry* {
        const auto i = std::lower_bound(known.begin(), known.end(), path, [&](const KnownEntry& e, std::string_view p) { return pathOf(e) < p; });
        return i != known.end() && pathOf(*i) == path ? &*i : nullptr;
    };

    const int64_t now = int64_t(time(nullptr));
    using Clock = std::chrono::steady_clock;
    auto shown = Clock::now();
    Clock::duration pause = std::chrono::seconds(10);

    if (!addresses.empty()) {
        struct PendingAddress {
            std::string path;
            Stamp stamp;
            int64_t added = 0;
            bool existed = false;
            std::vector<Track> tracks;
        };
        std::vector<PendingAddress> batch;
        auto batchBegan = Clock::now();
        const auto flushBatch = [&](bool more) {
            if (batch.empty()) return;
            std::unique_lock lock(database_);
            {
                Transaction t(db_);
                Statement delTracks(db_, "DELETE FROM tracks WHERE path = ?"), delFailed(db_, "DELETE FROM failed WHERE path = ?");
                Statement insert(db_, "INSERT INTO tracks VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
                for (auto& p : batch) {
                    delTracks.run(p.path);
                    delFailed.run(p.path);
                    failed.erase(p.path);
                    ++(p.existed ? result.updated : result.added);
                    for (size_t i = 0; i < p.tracks.size(); ++i) {
                        const Track& x = p.tracks[i];
                        insert.run(p.path, int64_t(i), int64_t(x.subsong()), x.start(), x.end(), x.length, p.stamp.size, p.stamp.modified, p.added, x.tags.pack(), x.info.pack(),
                                   x.sheet().empty() ? std::string() : x.path.str(), x.size, x.modified);
                    }
                    p.tracks.clear();
                }
                t.commit();
            }
            batch.clear();
            if (const auto start = Clock::now(); more && options.partly && !stopped() && start - shown > pause) {
                read();
                lock.unlock();
                options.partly();
                shown = Clock::now();
                pause = std::max(pause, (shown - start) * 30);
            }
        };

        for (auto& root : addresses) {
            if (stopped()) break;
            bool any = false;
            std::string groupPath;
            std::vector<Track> groupTracks;
            const auto finishGroup = [&] {
                if (groupTracks.empty()) return;
                Stamp stamp;
                for (const auto& t : groupTracks) stamp.modified = contents(t, stamp.modified);
                KnownEntry* k = findKnown(groupPath);
                if (k) {
                    if (k->seen) { groupTracks.clear(); groupPath.clear(); return; }
                    k->seen = true;
                    if (same({k->modified, k->fileSize}, stamp) && !named.count(groupPath)) {
                        ++result.unchanged;
                        groupTracks.clear();
                        groupPath.clear();
                        return;
                    }
                }
                if (batch.empty()) batchBegan = Clock::now();
                batch.push_back({std::move(groupPath), stamp, k ? k->added : now, k != nullptr, std::move(groupTracks)});
                groupPath.clear();
                groupTracks.clear();
                if (batch.size() >= 200 || Clock::now() - batchBegan >= std::chrono::seconds(5)) flushBatch(true);
            };
            const auto take = [&](Track&& t) {
                if (stopped()) return;
                std::string path = t.path.str();
                if (!inside(path, root)) return;
                any = true;
                if (!wanted(path)) return;
                if (!groupTracks.empty() && path != groupPath) finishGroup();
                if (groupTracks.empty()) groupPath = std::move(path);
                groupTracks.push_back(std::move(t));
            };
            try {
                if (options.listEach) options.listEach(root, take, options.looking);
                else if (options.list) {
                    for (auto& t : options.list(root, options.looking)) {
                        if (stopped()) break;
                        take(std::move(t));
                    }
                } else throw Error("no component knows it");
                if (!stopped()) finishGroup();
                flushBatch(false);
            } catch (const std::exception& e) {
                any = false;
                groupTracks.clear();
                groupPath.clear();
                if (stopped()) flushBatch(false);
                else {
                    batch.clear();
                    result.errors.push_back(root + ": " + e.what());
                }
            }
            if (!any) unreadable.push_back(root);
        }
    }

    std::set<std::string, std::less<>> missing; // of the single files
    if (!options.all)
        for (auto& path : options.files) {
            struct stat s{};
            if (!within(path, roots) || isAddress(path) || !isAudioFile(path)) continue;
            if (stat(path.c_str(), &s) == 0) found[path] = {int64_t(s.st_mtime), int64_t(s.st_size), 0};
            else if (errno == ENOENT) missing.insert(path);
        }

    std::erase_if(found, [&](auto& f) { return !wanted(f.first); });

    std::vector<std::pair<std::string, Stamp>> work;
    for (auto& [path, stamp] : found) {
        KnownEntry* k = findKnown(path);
        if (k) k->seen = true;
        const auto f = failed.find(path);
        if (k && same({k->modified, k->fileSize}, stamp) && !named.count(path)) ++result.unchanged;
        else if (f != failed.end() && same(f->second.stamp, stamp) && f->second.readers == readBy(path) && (!isSheet(path) || f->second.stamp.folder == stamp.folder)) ++result.failedBefore;
        else work.emplace_back(path, stamp);
    }

    // Gone: what was looked for in vain, and what is in no folder of the library any more
    const auto isGone = [&](std::string_view path) {
        if (!within(path, roots) || (within(path, looked) && !within(path, unreadable))) return true;
        if (!missing.empty() && missing.count(path)) return true;
        if (!types.restrict.empty() || !types.exclude.empty()) return !wanted(std::string(path));
        return false;
    };
    std::vector<std::string> gone;
    for (const auto& e : known) {
        if (e.seen) continue;
        const std::string_view path = pathOf(e);
        if (isGone(path)) gone.emplace_back(path);
    }
    size_t goneFailures = 0;
    for (auto& [path, f] : failed)
        if (!found.count(path) && isGone(path) && !findKnown(path)) { gone.push_back(path); ++goneFailures; }

    // Reading waits for the disk more than for the processor. The database is written from here only.
    if (!work.empty()) {
        struct Read { std::vector<Track> tracks; std::string error; bool readable = true; };
        std::vector<Read> reads(work.size());
        enum : char { Waiting, Done, Left };
        std::vector<std::atomic<char>> ready(work.size());
        std::atomic<size_t> next{0};
        std::vector<std::thread> readers;
        struct Join { std::vector<std::thread>& t; std::atomic<size_t>& next; ~Join() { next = SIZE_MAX / 2; for (auto& r : t) r.join(); } } join{readers, next};
        const size_t count = std::min<size_t>(work.size(), std::any_of(roots.begin(), roots.end(), [](auto& f) { return onNetwork(f); }) ? 8 : std::clamp(std::thread::hardware_concurrency(), 2u, 8u));
        for (size_t i = 0; i < count; ++i)
            readers.emplace_back([&] {
                for (size_t n; !stopped() && (n = next++) < work.size();) {
                    try {
                        reads[n].tracks = reader(work[n].first);
                        if (reads[n].tracks.empty()) reads[n].error = "no tracks";
                    }
                    catch (const std::exception& e) { reads[n].error = e.what(); }
                    catch (...) { reads[n].error = "unknown error"; }
                    if (!reads[n].error.empty()) reads[n].readable = isReadable(work[n].first);
                    ready[n] = Done;
                    ready[n].notify_one();
                }
                // Wakes the writer if we stopped early.
                if (stopped()) for (auto& r : ready) { char waiting = Waiting; r.compare_exchange_strong(waiting, Left); r.notify_one(); }
            });

        size_t at = 0;
        // Stores what was read from there up to end. After a stop, only what read well: the rest may have failed because of it.
        const auto store = [&](size_t end) {
            Transaction t(db_);
            Statement delTracks(db_, "DELETE FROM tracks WHERE path = ?"), delFailed(db_, "DELETE FROM failed WHERE path = ?");
            Statement insert(db_, "INSERT INTO tracks VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
            Statement insertFailed(db_, "INSERT INTO failed VALUES (?, ?, ?, ?, ?)");
            for (; at < end; ++at) {
                const auto& [path, stamp] = work[at];
                Read& r = reads[at];
                if (ready[at] != Done || (stopped() && !r.error.empty())) continue;
                const KnownEntry* k = findKnown(path);
                if (!r.error.empty() && types.allow(path)) result.errors.push_back(r.error.find(path) == r.error.npos ? path + ": " + r.error : r.error);
                if (!r.readable) continue; // the connection was lost, say: what is known stays, and the next scan tries again
                delTracks.run(path);
                delFailed.run(path);
                if (!r.error.empty()) {
                    if (k) ++result.removed;
                    // One that is still being written may read well later without looking any different
                    if (now - std::max(stamp.modified, isSheet(path) ? stamp.folder : 0) > 60)
                        insertFailed.run(path, stamp.size, stamp.modified, stamp.folder, readBy(path));
                    continue;
                }
                ++(k ? result.updated : result.added);
                const int64_t added = k ? k->added : now;
                for (size_t i = 0; i < r.tracks.size(); ++i) {
                    const Track& x = r.tracks[i];
                    insert.run(path, int64_t(i), int64_t(x.subsong()), x.start(), x.end(), x.length, stamp.size, stamp.modified, added, x.tags.pack(), x.info.pack(),
                               x.sheet().empty() ? std::string() : x.path.str(), x.size, x.modified);
                }
                r = {};
            }
            t.commit();
        };
        while (at < work.size() && !stopped()) {
            // At most this much is lost if the program is killed: 200 files, or 5 seconds where they come slowly
            const auto began = Clock::now();
            size_t end = at;
            while (end < work.size() && end < at + 200 && !stopped() && (end == at || Clock::now() - began < std::chrono::seconds(5))) {
                ready[end].wait(Waiting);
                if (progress && !stopped()) progress(end + 1, work.size());
                ++end;
            }
            if (stopped()) break;
            std::unique_lock lock(database_);
            store(end);
            if (const auto start = Clock::now(); options.partly && at < work.size() && start - shown > pause) {
                read();
                lock.unlock();
                options.partly();
                shown = Clock::now();
                pause = std::max(pause, (shown - start) * 30);
            }
        }
        if (stopped()) { // the files being read are finished, and the next scan goes on from there
            for (auto& r : readers) r.join();
            readers.clear();
            std::lock_guard lock(database_);
            store(work.size());
        }
    }

    // Free scan temporaries before loading the new snapshot so they do not overlap in memory
    std::vector<std::pair<std::string, Stamp>>().swap(work);
    std::vector<KnownEntry>().swap(known);
    std::vector<char>().swap(knownPaths);
    failed.clear();
    walk.files.clear();
    missing.clear();
    named.clear();

    std::lock_guard lock(database_);
    if (!stopped() && !gone.empty()) {
        Transaction t(db_);
        Statement delTracks(db_, "DELETE FROM tracks WHERE path = ?"), delFailed(db_, "DELETE FROM failed WHERE path = ?");
        for (auto& path : gone) { delTracks.run(path); delFailed.run(path); }
        t.commit();
        result.removed += gone.size() - goneFailures;
    }
    std::vector<std::string>().swap(gone);
    bool hidden;
    { std::lock_guard quiet(mutex_); hidden = hidden_; }
    const size_t before = tracks()->size();
    if (result.added || result.updated || result.removed || hidden) read();
    sqlite3_db_release_memory(db_);
    result.returned = hidden && tracks()->size() != before;
    return result;
}

std::vector<bool> findDoubles(const std::vector<const Track*>& tracks) {
    struct File { bool alone = false; std::map<std::string, size_t> sheets; std::string best; bool divided = false; };
    std::unordered_map<std::string, File> files; // only those that sheets name
    for (auto* t : tracks) if (!t->sheet().empty()) ++files[t->path.str()].sheets[t->sheet().str()];
    std::vector<bool> out(tracks.size());
    if (files.empty()) return out;
    for (auto* t : tracks) if (t->sheet().empty()) if (const auto f = files.find(t->path.str()); f != files.end()) f->second.alone = true;
    for (auto& [path, f] : files) {
        size_t most = 0;
        for (auto& [sheet, count] : f.sheets) if (count > most) { most = count; f.best = sheet; }
        f.divided = most > 1;
    }
    for (size_t i = 0; i < tracks.size(); ++i) {
        const auto f = files.find(tracks[i]->path.str());
        if (f == files.end()) continue;
        const bool sheetCounts = f->second.divided || !f->second.alone;
        out[i] = tracks[i]->sheet().empty() ? sheetCounts : !sheetCounts || tracks[i]->sheet().str() != f->second.best;
    }
    return out;
}

std::vector<uint32_t> fileNumbers(const std::vector<Track>& tracks) {
    std::vector<uint32_t> out;
    out.reserve(tracks.size());
    if (tracks.empty()) return out;
    std::string prev = tracks[0].path.str();
    out.push_back(0);
    for (size_t i = 1; i < tracks.size(); ++i) {
        std::string cur = tracks[i].path.str();
        if (cur == prev) out.push_back(out.back());
        else if (cur > prev) { out.push_back(out.back() + 1); prev = std::move(cur); }
        else {
            std::unordered_map<std::string, uint32_t> numbers;
            numbers.reserve(out.back() + 1);
            for (size_t j = 0; j < i; ++j)
                if (j == 0 || out[j] != out[j - 1]) numbers.emplace(tracks[j].path.str(), out[j]);
            out.push_back(numbers.emplace(std::move(cur), uint32_t(numbers.size())).first->second);
            for (++i; i < tracks.size(); ++i)
                out.push_back(numbers.emplace(tracks[i].path.str(), uint32_t(numbers.size())).first->second);
            break;
        }
    }
    return out;
}
size_t countFiles(const std::vector<Track>& tracks) {
    const auto n = fileNumbers(tracks);
    return n.empty() ? 0 : size_t(*std::max_element(n.begin(), n.end())) + 1;
}

void Library::moved(const std::map<std::string, std::string>& paths) {
    std::lock_guard lock(database_);
    Transaction t(db_);
    Statement(db_, "CREATE INDEX moving ON tracks (audio)").run(); // or each file would mean looking at all tracks
    {
        Statement file(db_, "UPDATE OR REPLACE tracks SET path = ? WHERE path = ?"), audio(db_, "UPDATE tracks SET audio = ? WHERE audio = ?");
        for (auto& [from, to] : paths) { file.run(to, from); audio.run(to, from); }
    }
    Statement(db_, "DROP INDEX moving").run();
    t.commit();
    read();
}

} // namespace lv::library
