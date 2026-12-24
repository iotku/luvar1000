#include "library.h"
#include "core/text.h"

#include <sqlite3.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <sys/stat.h>
#include <thread>

namespace lv::library {
namespace {

namespace fs = std::filesystem;
using core::Track;
using Fields = std::vector<std::pair<std::string, std::string>>;

constexpr int kVersion = 1;

void check(sqlite3* db, int code) {
    if (code != SQLITE_OK && code != SQLITE_DONE && code != SQLITE_ROW) throw Error(std::string("library database: ") + sqlite3_errmsg(db));
}
void execute(sqlite3* db, const char* sql) { check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr)); }

class Statement {
    sqlite3* db_;
    sqlite3_stmt* s_ = nullptr;

public:
    Statement(sqlite3* db, const char* sql) : db_(db) { check(db, sqlite3_prepare_v2(db, sql, -1, &s_, nullptr)); }
    ~Statement() { sqlite3_finalize(s_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bind(int i, const std::string& v) { check(db_, sqlite3_bind_blob(s_, i, v.data(), int(v.size()), SQLITE_TRANSIENT)); }
    void bind(int i, int64_t v) { check(db_, sqlite3_bind_int64(s_, i, v)); }
    void bind(int i, double v) { check(db_, sqlite3_bind_double(s_, i, v)); }
    template <class... T> void run(const T&... values) {
        int i = 0;
        (bind(++i, values), ...);
        step();
        check(db_, sqlite3_reset(s_));
    }
    bool step() { const int code = sqlite3_step(s_); check(db_, code); return code == SQLITE_ROW; }
    std::string text(int i) { const void* p = sqlite3_column_blob(s_, i); return p ? std::string(static_cast<const char*>(p), size_t(sqlite3_column_bytes(s_, i))) : ""; }
    int64_t integer(int i) { return sqlite3_column_int64(s_, i); }
    double real(int i) { return sqlite3_column_double(s_, i); }
};

class Transaction {
    sqlite3* db_;
    bool done_ = false;

public:
    explicit Transaction(sqlite3* db) : db_(db) { execute(db, "BEGIN IMMEDIATE"); }
    ~Transaction() { if (!done_) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr); }
    void commit() { execute(db_, "COMMIT"); done_ = true; }
};

// Names and values, each ended by a zero byte, which neither can hold.
std::string pack(const Fields& fields) {
    std::string out;
    for (auto& [name, value] : fields) {
        for (const std::string* s : {&name, &value}) { out += s->substr(0, s->find('\0')); out += '\0'; }
    }
    return out;
}
Fields unpack(const std::string& s) {
    Fields out;
    for (size_t at = 0; at < s.size();) {
        const size_t middle = s.find('\0', at), end = middle == s.npos ? s.npos : s.find('\0', middle + 1);
        if (end == s.npos) break;
        out.emplace_back(s.substr(at, middle - at), s.substr(middle + 1, end - middle - 1));
        at = end + 1;
    }
    return out;
}

bool inside(const std::string& path, const std::string& folder) {
    return path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 && (folder.back() == '/' || path[folder.size()] == '/');
}

struct Stamp { int64_t modified, size; bool operator==(const Stamp&) const = default; };

// Files by path. False if something could not be read, or if the whole folder is missing or empty, as
// when a drive is not mounted: then nothing in it is taken for deleted.
bool walk(const std::string& folder, std::map<std::string, Stamp>& files, std::vector<std::string>& errors, const std::atomic<bool>* cancel) {
    std::set<std::pair<dev_t, ino_t>> visited; // links may lead back
    bool complete = true, any = false;
    std::vector<std::string> pending{folder};
    while (!pending.empty() && !(cancel && *cancel)) {
        const std::string at = std::move(pending.back());
        pending.pop_back();
        struct stat s{};
        if (stat(at.c_str(), &s)) {
            complete = false;
            errors.push_back(at + ": " + std::strerror(errno));
            continue;
        }
        if (!visited.emplace(s.st_dev, s.st_ino).second) continue;
        std::error_code error;
        for (fs::directory_iterator i(at, error), end; !error && i != end; i.increment(error)) {
            const std::string path = i->path().string();
            any = true;
            if (i->path().filename().string()[0] == '.') continue;
            if (stat(path.c_str(), &s)) {
                if (errno != ENOENT) { complete = false; errors.push_back(path + ": " + std::strerror(errno)); }
                continue; // otherwise a link to nothing
            }
            if (S_ISDIR(s.st_mode)) pending.push_back(path);
            else if (S_ISREG(s.st_mode) && isAudioFile(path)) files[path] = {int64_t(s.st_mtime), int64_t(s.st_size)};
        }
        if (error) { complete = false; errors.push_back(at + ": " + error.message()); }
    }
    return complete && any;
}

} // namespace

bool isAudioFile(const std::string& path) {
    static const std::set<std::string> known = {"flac", "mp3", "ogg", "oga", "opus", "m4a", "mp4", "m4b", "aac", "wav", "w64", "rf64", "aif", "aiff", "aifc", "caf", "wv",
                                                "ape", "tta", "tak", "mpc", "mp+", "mpp", "wma", "asf", "dsf", "dff", "ac3", "dts", "mka", "au", "snd", "spx", "shn", "mp2"};
    const size_t dot = path.rfind('.');
    return dot != path.npos && known.count(core::lower(path.substr(dot + 1)));
}

std::string Library::defaultPath() {
    const char* data = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    if (!(data && *data == '/') && !home) throw Error("neither XDG_DATA_HOME nor HOME is set");
    return (data && *data == '/' ? std::string(data) : std::string(home) + "/.local/share") + "/" APP_NAME "/library.db";
}

Library::Library(const std::string& path) {
    if (path != ":memory:") {
        std::error_code error;
        fs::create_directories(fs::path(path).parent_path(), error);
    }
    const int code = sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    try {
        if (code != SQLITE_OK) throw Error("cannot open " + path + ": " + sqlite3_errmsg(db_));
        sqlite3_busy_timeout(db_, 5000);
        execute(db_, "PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL");
        int64_t version = 0;
        { Statement s(db_, "PRAGMA user_version"); if (s.step()) version = s.integer(0); }
        if (version > kVersion) throw Error(path + " was made by a newer version");
        if (version == 0) {
            Transaction t(db_);
            execute(db_, "CREATE TABLE IF NOT EXISTS folders (path BLOB PRIMARY KEY) WITHOUT ROWID;"
                         "CREATE TABLE IF NOT EXISTS tracks (path BLOB, number INTEGER, subsong INTEGER, start REAL, finish REAL, length REAL,"
                         " size INTEGER, modified INTEGER, added INTEGER, tags BLOB, info BLOB, PRIMARY KEY (path, number)) WITHOUT ROWID;"
                         "PRAGMA user_version = 1");
            t.commit();
        }
        load();
    } catch (...) {
        sqlite3_close(db_);
        throw;
    }
}
Library::~Library() { sqlite3_close(db_); }

void Library::load() {
    auto all = std::make_shared<std::vector<Track>>();
    Statement s(db_, "SELECT path, subsong, start, finish, length, size, modified, added, tags, info FROM tracks ORDER BY path, number");
    while (s.step()) {
        Track t;
        t.path = s.text(0);
        t.subsong = uint32_t(s.integer(1));
        t.start = s.real(2);
        t.end = s.real(3);
        t.length = s.real(4);
        t.size = s.integer(5);
        t.modified = s.integer(6);
        t.added = s.integer(7);
        t.tags = unpack(s.text(8));
        t.info = unpack(s.text(9));
        all->push_back(std::move(t));
    }
    tracks_ = std::move(all);
}

std::shared_ptr<const std::vector<Track>> Library::tracks() const { std::lock_guard lock(mutex_); return tracks_; }

std::vector<std::string> Library::folders() const {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    Statement s(db_, "SELECT path FROM folders ORDER BY path");
    while (s.step()) out.push_back(s.text(0));
    return out;
}

static std::string normal(const std::string& path) {
    std::string p = fs::absolute(path).lexically_normal().string();
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    return p;
}

void Library::addFolder(const std::string& path) {
    const std::string folder = normal(path);
    if (!fs::is_directory(folder)) throw Error(folder + " is not a folder");
    std::lock_guard lock(mutex_);
    Statement(db_, "INSERT OR IGNORE INTO folders VALUES (?)").run(folder);
}

void Library::removeFolder(const std::string& path) {
    std::lock_guard lock(mutex_);
    Statement(db_, "DELETE FROM folders WHERE path = ?").run(normal(path));
    if (!sqlite3_changes(db_)) throw Error(normal(path) + " is not in the library");
}

ScanResult Library::scan(const Reader& reader, const std::function<void(size_t, size_t)>& progress, const std::atomic<bool>* cancel) {
    std::lock_guard one(scanning_);
    const auto stopped = [cancel] { return cancel && *cancel; };
    ScanResult result;
    const auto roots = folders();
    std::map<std::string, Stamp> found;
    std::vector<std::string> unreadable; // folders whose tracks must stay
    for (auto& root : roots) if (!walk(root, found, result.errors, cancel)) unreadable.push_back(root);

    struct Known { Stamp stamp; int64_t added; };
    std::map<std::string, Known> known;
    for (auto& t : *tracks()) known.emplace(t.path, Known{{t.modified, t.size}, t.added});
    std::vector<std::string> gone;
    for (auto& [path, k] : known) {
        if (found.count(path)) continue;
        const bool keep = std::any_of(unreadable.begin(), unreadable.end(), [&, &p = path](auto& root) { return inside(p, root); });
        if (!keep) gone.push_back(path);
    }
    std::vector<std::pair<std::string, Stamp>> work;
    for (auto& [path, stamp] : found) {
        const auto k = known.find(path);
        if (k != known.end() && k->second.stamp == stamp) ++result.unchanged;
        else work.emplace_back(path, stamp);
    }

    // Reading waits for the disk more than for the processor. The database is written from here only.
    struct Read { std::vector<Track> tracks; std::string error; };
    std::vector<Read> reads(work.size());
    std::vector<std::atomic<bool>> ready(work.size());
    std::atomic<size_t> next{0};
    std::vector<std::thread> readers;
    struct Join { std::vector<std::thread>& t; std::atomic<size_t>& next; ~Join() { next = SIZE_MAX / 2; for (auto& r : t) r.join(); } } join{readers, next};
    const size_t count = std::min<size_t>(work.size(), std::clamp(std::thread::hardware_concurrency(), 2u, 8u));
    for (size_t i = 0; i < count; ++i)
        readers.emplace_back([&] {
            for (size_t n; !stopped() && (n = next++) < work.size();) {
                try { reads[n].tracks = reader(work[n].first); if (reads[n].tracks.empty()) reads[n].error = "no tracks"; }
                catch (const std::exception& e) { reads[n].error = e.what(); }
                catch (...) { reads[n].error = "unknown error"; }
                ready[n] = true;
                ready[n].notify_one();
            }
            // Wakes the writer if we stopped early.
            if (stopped()) for (auto& r : ready) { r = true; r.notify_one(); }
        });

    const int64_t now = int64_t(time(nullptr));
    const auto remove = [&](const std::string& path) { Statement(db_, "DELETE FROM tracks WHERE path = ?").run(path); };
    for (size_t at = 0; at < work.size() && !stopped();) {
        const size_t end = std::min(work.size(), at + 200); // what a crash or a cancel can lose
        for (size_t i = at; i < end; ++i) {
            ready[i].wait(false);
            if (progress && !stopped()) progress(i + 1, work.size());
        }
        if (stopped()) break;
        std::lock_guard lock(mutex_);
        Transaction t(db_);
        Statement insert(db_, "INSERT INTO tracks VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
        for (; at < end; ++at) {
            const auto& [path, stamp] = work[at];
            Read& r = reads[at];
            const auto k = known.find(path);
            remove(path);
            if (!r.error.empty()) {
                result.errors.push_back(r.error.find(path) == r.error.npos ? path + ": " + r.error : r.error);
                if (k != known.end()) ++result.removed;
                continue;
            }
            ++(k == known.end() ? result.added : result.updated);
            const int64_t added = k == known.end() ? now : k->second.added;
            for (size_t i = 0; i < r.tracks.size(); ++i) {
                const Track& x = r.tracks[i];
                insert.run(path, int64_t(i), int64_t(x.subsong), x.start, x.end, x.length, stamp.size, stamp.modified, added, pack(x.tags), pack(x.info));
            }
            r = {};
        }
        t.commit();
    }
    std::lock_guard lock(mutex_);
    if (!stopped()) {
        Transaction t(db_);
        for (auto& path : gone) remove(path);
        t.commit();
        result.removed += gone.size();
    }
    load();
    return result;
}

} // namespace lv::library
