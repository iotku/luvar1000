// The little of SQLite that the library and the playlists share.
#pragma once
#include "library.h"

#include <sqlite3.h>

namespace lv::library {

inline void check(sqlite3* db, int code) {
    if (code != SQLITE_OK && code != SQLITE_DONE && code != SQLITE_ROW) throw Error(std::string("library database: ") + sqlite3_errmsg(db));
}
inline void execute(sqlite3* db, const char* sql) { check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr)); }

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
        [[maybe_unused]] int i = 0; // without values
        (bind(++i, values), ...);
        step();
        check(db_, sqlite3_reset(s_));
    }
    bool step() { const int code = sqlite3_step(s_); check(db_, code); return code == SQLITE_ROW; }
    void reset() { check(db_, sqlite3_reset(s_)); }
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

// Opens or creates a database, with the tables of this version. upgrades[n] turns version n + 1 into
// n + 2. Throws Error for a newer one.
sqlite3* openDatabase(const std::string& path, int version, const char* tables, const std::vector<const char*>& upgrades = {});

} // namespace lv::library
