// The music library: what is in the user's folders, kept in a database between runs.
#pragma once
#include "core/query.h"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>

struct sqlite3;
namespace lv::audio { struct TrackInfo; }

namespace lv::library {

struct Error : std::runtime_error { using std::runtime_error::runtime_error; };

// The tracks in a file: several for one with a cue sheet, or for a .cue file, whose tracks name the
// audio file as their path. Throws if it cannot be played.
using Reader = std::function<std::vector<core::Track>(const std::string& path)>;
std::vector<core::Track> readTracks(const std::string& path); // tags and length, through FFmpeg
std::vector<core::Track> readAddress(const std::string& path, const std::function<bool()>& cancelled); // the same from the web; cancelled is asked while waiting
core::Fields about(const audio::TrackInfo& info, double bitrate); // for Track::info; bitrate 0 if unknown

struct ScanResult { size_t added = 0, updated = 0, removed = 0, unchanged = 0, failedBefore = 0; bool returned = false; /* tracks that removeFolder() hid, as their folder was added again */ std::vector<std::string> errors; };

struct ScanOptions {
    bool all = true;                         // every folder; otherwise these folders and files of the library
    std::vector<std::string> folders, files; // the files are read in any case
    // Names what would read a file. Those that could not be read are tried again once they or this change.
    std::function<std::string(const std::string& path)> readers;
    // The tracks in a folder that is an address, see isAddress(). Those are read by who lists them. Throws if it cannot.
    std::function<std::vector<core::Track>(const std::string& folder, const std::function<void(size_t)>& looking)> list;
    std::function<void(const std::string& folder, const std::function<void(core::Track&&)>& take, const std::function<void(size_t)>& looking)> listEach;
    std::function<void(size_t)> looking;     // files found so far, from several threads
    std::function<void()> partly;            // tracks() has some of the new ones, during a long scan
};

using Sheets = std::map<std::string, std::string>;

class Library {
public:
    // Created if missing; ":memory:" keeps it in memory. Without load, tracks() is empty until load().
    explicit Library(const std::string& databasePath, bool load = true);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    static std::string defaultPath(); // <APP_NAME>/library.db in the user's data directory

    std::vector<std::string> folders() const;
    void addFolder(const std::string& path); // or an address, such as "scheme://name"
    void removeFolder(const std::string& path); // tracks() lacks its tracks at once; the database, from the next scan on

    // Only files that match one of the first patterns and none of the second, such as "*.cue;*.ogg".
    // An empty restrict means all. Holds from the next load() and scan() on.
    void setTypes(const std::string& restrict, const std::string& exclude);

    void load(); // reads the database, which takes a while if there is much in it

    // Reads new and changed files, and forgets those that are gone. Tracks in a folder that is itself
    // missing, such as an unplugged drive, are kept. progress(done, total) comes from this thread.
    // After cancel, what was read is kept, and the next scan reads only the rest.
    ScanResult scan(const Reader& reader, const std::function<void(size_t, size_t)>& progress = {}, const std::atomic<bool>* cancel = nullptr, const ScanOptions& options = {});

    // Files that were moved, by old path. They keep the date they were added.
    void moved(const std::map<std::string, std::string>& paths);

    // A snapshot, ordered by path. Cheap to copy; unaffected by later scans.
    std::shared_ptr<const std::vector<core::Track>> tracks() const;
    // The .cue file that names each audio file which has one, also where tracks() leaves its tracks out.
    std::shared_ptr<const Sheets> sheets() const;

private:
    struct Types { std::vector<std::string> restrict, exclude; bool allow(const std::string& path) const; };
    Types types() const { std::lock_guard lock(mutex_); return types_; }
    void read();       // the tracks; these two with database_ locked
    void readFolders();
    sqlite3* db_ = nullptr;
    std::mutex database_;      // first, if both are needed
    mutable std::mutex mutex_; // guards what is below, and is never held for long
    std::mutex scanning_;      // one scan at a time
    std::vector<std::string> folders_;
    Types types_;
    std::shared_ptr<const std::vector<core::Track>> tracks_ = std::make_shared<const std::vector<core::Track>>();
    bool hidden_ = false; // the database has tracks that are in no folder, or of a type that is left out
    std::shared_ptr<const Sheets> sheets_ = std::make_shared<const Sheets>();
};

bool isAddress(const std::string& folder); // rather than a folder of the system; not one on the web

// Whether a folder is on another computer. Changes made there are not noticed. mounts: as in /proc/self/mounts
bool onNetwork(const std::string& path);
bool onNetwork(const std::string& path, const std::string& mounts);

// Marks what would show the same music twice. The tracks of a cue sheet stand for the audio file they play from,
// unless the sheet does not divide it: then the file itself has the better tags. Of several sheets, one counts.
std::vector<bool> findDoubles(const std::vector<const core::Track*>& tracks);

// Numbers the files that tracks play from. Tracks of one file, as from a cue sheet, share its number.
std::vector<uint32_t> fileNumbers(const std::vector<core::Track>& tracks);
size_t countFiles(const std::vector<core::Track>& tracks);

bool isReadable(const std::string& path); // whether its contents can be had at all, whatever they are

bool isAudioFile(const std::string& path); // by extension
bool isNativeAudioFile(const std::string& path); // without components
void setMoreAudioFiles(std::vector<std::string> extensions); // that decoder components play; in lower case
std::vector<std::string> audioExtensions(); // all of them, sorted

} // namespace lv::library
