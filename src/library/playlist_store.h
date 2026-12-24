// Keeps the playlists between runs.
#pragma once
#include "core/playlists.h"
#include "library.h"

namespace lv::library {

class PlaylistStore {
public:
    explicit PlaylistStore(const std::string& databasePath); // created if missing
    ~PlaylistStore();
    PlaylistStore(const PlaylistStore&) = delete;
    PlaylistStore& operator=(const PlaylistStore&) = delete;

    static std::string defaultPath(); // <APP_NAME>/playlists.db in the user's data directory

    std::vector<core::Playlist> load();
    void save(const std::vector<core::Playlist>& lists); // writes only what changed since the last load or save

private:
    sqlite3* db_;
    std::map<uint64_t, uint64_t> saved_; // playlist and its revision
};

} // namespace lv::library
