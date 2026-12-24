// The music library: what is in the user's folders, kept in a database between runs.
#pragma once
#include "core/query.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>

struct sqlite3;

namespace lv::library {

struct Error : std::runtime_error { using std::runtime_error::runtime_error; };

// The tracks in a file: several for one with a cue sheet, or for a .cue file, whose tracks name the
// audio file as their path. Throws if it cannot be played.
using Reader = std::function<std::vector<core::Track>(const std::string& path)>;
std::vector<core::Track> readTracks(const std::string& path); // tags and length, through FFmpeg

struct ScanResult { size_t added = 0, updated = 0, removed = 0, unchanged = 0; std::vector<std::string> errors; };

class Library {
public:
    explicit Library(const std::string& databasePath); // created if missing; ":memory:" keeps it in memory
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    static std::string defaultPath(); // <APP_NAME>/library.db in the user's data directory

    std::vector<std::string> folders() const;
    void addFolder(const std::string& path);
    void removeFolder(const std::string& path); // its tracks go at the next scan

    // Reads new and changed files, and forgets those that are gone. Tracks in a folder that is itself
    // missing, such as an unplugged drive, are kept. progress(done, total) comes from this thread.
    ScanResult scan(const Reader& reader, const std::function<void(size_t, size_t)>& progress = {}, const std::atomic<bool>* cancel = nullptr);

    // Files that were moved, by old path. They keep the date they were added.
    void moved(const std::map<std::string, std::string>& paths);

    // A snapshot, ordered by path. Cheap to copy; unaffected by later scans.
    std::shared_ptr<const std::vector<core::Track>> tracks() const;

private:
    void load();
    sqlite3* db_ = nullptr;
    mutable std::mutex mutex_; // guards the database and the snapshot
    std::mutex scanning_;      // one scan at a time
    std::shared_ptr<const std::vector<core::Track>> tracks_;
};

bool isAudioFile(const std::string& path); // by extension
bool isNativeAudioFile(const std::string& path); // without components
void setMoreAudioFiles(std::vector<std::string> extensions); // that decoder components play; in lower case
std::vector<std::string> audioExtensions(); // all of them, sorted

} // namespace lv::library
