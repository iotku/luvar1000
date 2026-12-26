// Keeps the playback statistics between runs, in a file of their own.
#pragma once
#include "core/statistics.h"
#include "library.h"

namespace lv::library {

class StatisticsStore {
public:
    explicit StatisticsStore(const std::string& databasePath); // created if missing. Throws Error, as do the others
    ~StatisticsStore();
    StatisticsStore(const StatisticsStore&) = delete;
    StatisticsStore& operator=(const StatisticsStore&) = delete;

    core::Statistics::Entries load();
    void save(const core::Statistics::Entries& changed); // from any thread; empty ones are removed

private:
    std::mutex mutex_;
    sqlite3* db_;
};

} // namespace lv::library
