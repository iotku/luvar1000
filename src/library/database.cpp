#include "database.h"

namespace lv::library {

sqlite3* openDatabase(const std::string& path, int version, const char* tables) {
    if (path != ":memory:") {
        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    }
    sqlite3* db = nullptr;
    const int code = sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    try {
        if (code != SQLITE_OK) throw Error("cannot open " + path + ": " + sqlite3_errmsg(db));
        sqlite3_busy_timeout(db, 5000);
        execute(db, "PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL");
        Transaction t(db); // two programs may start at once
        int64_t found = 0;
        { Statement s(db, "PRAGMA user_version"); if (s.step()) found = s.integer(0); }
        if (found > version) throw Error(path + " was made by a newer version");
        if (found == 0) {
            execute(db, tables);
            execute(db, ("PRAGMA user_version = " + std::to_string(version)).c_str());
        }
        t.commit();
        return db;
    } catch (...) {
        sqlite3_close(db);
        throw;
    }
}

} // namespace lv::library
