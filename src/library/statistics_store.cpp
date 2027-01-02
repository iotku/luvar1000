#include "statistics_store.h"
#include "database.h"

namespace lv::library {

StatisticsStore::StatisticsStore(const std::string& path)
    : db_(openDatabase(path, 1, "CREATE TABLE statistics (track BLOB PRIMARY KEY, plays INTEGER, first INTEGER, last INTEGER, rating INTEGER) WITHOUT ROWID")) {}
StatisticsStore::~StatisticsStore() { sqlite3_close(db_); }

core::Statistics::Entries StatisticsStore::load() {
    std::lock_guard lock(mutex_);
    core::Statistics::Entries out;
    {
        Statement s(db_, "SELECT track, plays, first, last, rating FROM statistics ORDER BY track");
        while (s.step()) out.emplace_hint(out.end(), s.text(0), core::Statistic{s.integer(1), s.integer(2), s.integer(3), int(s.integer(4))});
    }
    sqlite3_db_release_memory(db_);
    return out;
}

void StatisticsStore::save(const core::Statistics::Entries& changed) {
    std::lock_guard lock(mutex_);
    Transaction t(db_);
    {
        Statement put(db_, "INSERT OR REPLACE INTO statistics VALUES (?, ?, ?, ?, ?)"), drop(db_, "DELETE FROM statistics WHERE track = ?");
        for (auto& [track, s] : changed) {
            if (s.empty()) drop.run(track);
            else put.run(track, s.plays, s.first, s.last, int64_t(s.rating));
        }
    }
    t.commit();
}

} // namespace lv::library
