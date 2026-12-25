#include "playlist_store.h"
#include "database.h"

namespace lv::library {

using core::Item;
using core::Playlist;
using core::Track;

PlaylistStore::PlaylistStore(const std::string& path)
    : db_(openDatabase(path, 2,
                       "CREATE TABLE playlists (id INTEGER PRIMARY KEY, place INTEGER, name BLOB, query BLOB, sorted INTEGER);"
                       "CREATE TABLE items (playlist INTEGER, place INTEGER, id INTEGER, path BLOB, subsong INTEGER, start REAL, finish REAL, length REAL,"
                       " size INTEGER, modified INTEGER, added INTEGER, tags BLOB, info BLOB, sheet BLOB, PRIMARY KEY (playlist, place)) WITHOUT ROWID;",
                       {"ALTER TABLE items ADD COLUMN sheet BLOB"})) {}
PlaylistStore::~PlaylistStore() { sqlite3_close(db_); }

std::string PlaylistStore::defaultPath() {
    const std::string library = Library::defaultPath();
    return library.substr(0, library.rfind('/')) + "/playlists.db";
}

std::vector<Playlist> PlaylistStore::load() {
    std::vector<Playlist> out;
    core::Packer packer;
    saved_.clear();
    Statement lists(db_, "SELECT id, name, query, sorted FROM playlists ORDER BY place");
    Statement items(db_, "SELECT id, path, subsong, start, finish, length, size, modified, added, tags, info, sheet FROM items WHERE playlist = ? ORDER BY place");
    while (lists.step()) {
        Playlist p;
        p.id = uint64_t(lists.integer(0));
        p.name = lists.text(1);
        p.query = lists.text(2);
        p.keepSorted = lists.integer(3);
        p.revision = out.size() + 1;
        items.bind(1, int64_t(p.id));
        while (items.step()) {
            Track t;
            t.path = packer.path(items.text(1));
            t.subsong = uint32_t(items.integer(2));
            t.start = items.real(3);
            t.end = items.real(4);
            t.length = items.real(5);
            t.size = items.integer(6);
            t.modified = items.integer(7);
            t.added = items.integer(8);
            t.tags = packer.fields(items.text(9));
            t.info = packer.fields(items.text(10));
            t.sheet = packer.path(items.text(11));
            p.items.push_back({uint64_t(items.integer(0)), std::make_shared<const Track>(std::move(t))});
        }
        items.reset();
        saved_[p.id] = p.revision;
        out.push_back(std::move(p));
    }
    return out;
}

void PlaylistStore::save(const std::vector<Playlist>& lists) {
    std::map<uint64_t, uint64_t> now;
    for (auto& p : lists) now[p.id] = p.revision;
    Transaction t(db_);
    Statement forget(db_, "DELETE FROM playlists WHERE id = ?"), clear(db_, "DELETE FROM items WHERE playlist = ?");
    for (auto& [id, revision] : saved_)
        if (!now.count(id)) { forget.run(int64_t(id)); clear.run(int64_t(id)); }
    Statement list(db_, "INSERT OR REPLACE INTO playlists VALUES (?, ?, ?, ?, ?)");
    Statement item(db_, "INSERT INTO items VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
    int64_t place = 0;
    for (auto& p : lists) {
        const int64_t id = int64_t(p.id);
        list.run(id, place++, p.name, p.query, int64_t(p.keepSorted));
        const auto before = saved_.find(p.id);
        if (before != saved_.end() && before->second == p.revision) continue;
        clear.run(id);
        int64_t at = 0;
        for (const Item& i : p.items) {
            const Track& x = *i.track;
            item.run(id, at++, int64_t(i.id), x.path.str(), int64_t(x.subsong), x.start, x.end, x.length, x.size, x.modified, x.added, x.tags.pack(), x.info.pack(), x.sheet.str());
        }
    }
    t.commit();
    saved_ = std::move(now);
}

} // namespace lv::library
