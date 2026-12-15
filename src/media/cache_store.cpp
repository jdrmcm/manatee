#include "media/cache_store.h"

#include <sqlite3.h>

#include <ctime>

#include "core/log.h"

namespace mt::media {

namespace {

bool exec(sqlite3* db, const char* sql) {
  char* err = nullptr;
  if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
    LOGW("sqlite: %s", err ? err : "error");
    sqlite3_free(err);
    return false;
  }
  return true;
}

struct Stmt {
  sqlite3_stmt* s = nullptr;
  Stmt(sqlite3* db, const char* sql) { sqlite3_prepare_v2(db, sql, -1, &s, nullptr); }
  ~Stmt() { sqlite3_finalize(s); }
  explicit operator bool() const { return s != nullptr; }
};

}  // namespace

CacheStore::~CacheStore() { close(); }

bool CacheStore::open(const std::string& path) {
  std::lock_guard<std::mutex> lock(mu_);
  if (db_) return true;
  if (sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                      nullptr) != SQLITE_OK) {
    LOGW("cannot open cache database");
    sqlite3_close(db_);
    db_ = nullptr;
    return false;
  }
  sqlite3_busy_timeout(db_, 2000);
  exec(db_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;");
  int version = 0;
  {
    Stmt st(db_, "PRAGMA user_version");
    if (st && sqlite3_step(st.s) == SQLITE_ROW) version = sqlite3_column_int(st.s, 0);
  }
  if (version > kSchemaVersion) {
    // Written by a newer build: start the cache over rather than misread
    // it. Download tables stay: their files are on disk.
    exec(db_, "DROP TABLE IF EXISTS entries;");
    version = 0;
  }
  if (version < 1) {
    exec(db_,
         "CREATE TABLE IF NOT EXISTS entries(key TEXT PRIMARY KEY, value TEXT NOT NULL, updated INTEGER NOT NULL);"
         "PRAGMA user_version=1;");
  }
  if (version < 2) {
    // Version 2: downloads and the offline library.
    exec(db_,
         "BEGIN;"
         "CREATE TABLE IF NOT EXISTS downloads("
         "  item_id TEXT PRIMARY KEY, kind INTEGER NOT NULL, series_id TEXT NOT NULL DEFAULT '',"
         "  season_id TEXT NOT NULL DEFAULT '', state INTEGER NOT NULL, error TEXT NOT NULL DEFAULT '',"
         "  volume TEXT NOT NULL, folder TEXT NOT NULL DEFAULT '', file TEXT NOT NULL DEFAULT '',"
         "  bytes_total INTEGER NOT NULL DEFAULT 0, bytes_done INTEGER NOT NULL DEFAULT 0,"
         "  bytes_synced INTEGER NOT NULL DEFAULT 0, extra_bytes INTEGER NOT NULL DEFAULT 0,"
         "  added INTEGER NOT NULL, completed INTEGER NOT NULL DEFAULT 0,"
         "  item TEXT NOT NULL DEFAULT '', files TEXT NOT NULL DEFAULT '');"
         "CREATE TABLE IF NOT EXISTS offline_items(id TEXT PRIMARY KEY, item TEXT NOT NULL);"
         "CREATE TABLE IF NOT EXISTS user_state(item_id TEXT PRIMARY KEY, position REAL NOT NULL,"
         "  played INTEGER NOT NULL, updated INTEGER NOT NULL, dirty INTEGER NOT NULL);"
         "PRAGMA user_version=2;"
         "COMMIT;");
  }
  if (version < 3) {
    // Version 3: audio and subtitle choice per library, show and movie.
    // Downloads gain their library id in the item JSON (filled in by the
    // next sync for older rows).
    exec(db_,
         "BEGIN;"
         "CREATE TABLE IF NOT EXISTS track_prefs(scope TEXT PRIMARY KEY, audio TEXT NOT NULL DEFAULT '',"
         "  subtitles TEXT NOT NULL DEFAULT '', updated INTEGER NOT NULL);"
         "PRAGMA user_version=3;"
         "COMMIT;");
  }
  if (version < 4) {
    // Version 4: downloads from other places than the Jellyfin server (a
    // media file address, a page yt-dlp reads). Empty source: Jellyfin.
    if (!exec(db_,
              "BEGIN;"
              "ALTER TABLE downloads ADD COLUMN source TEXT NOT NULL DEFAULT '';"
              "ALTER TABLE downloads ADD COLUMN source_url TEXT NOT NULL DEFAULT '';"
              "PRAGMA user_version=4;"
              "COMMIT;"))
      exec(db_, "ROLLBACK;");
  }
  if (version < 5) {
    // Version 5: the 3D or 180/360 layout picked for one file.
    if (!exec(db_,
              "BEGIN;"
              "ALTER TABLE track_prefs ADD COLUMN layout TEXT NOT NULL DEFAULT '';"
              "PRAGMA user_version=5;"
              "COMMIT;"))
      exec(db_, "ROLLBACK;");
  }
  return true;
}

void CacheStore::close() {
  std::lock_guard<std::mutex> lock(mu_);
  if (db_) sqlite3_close(db_);
  db_ = nullptr;
}

bool CacheStore::get(const std::string& key, std::string& value, int64_t* updated) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!db_) return false;
  Stmt st(db_, "SELECT value, updated FROM entries WHERE key = ?1");
  if (!st) return false;
  sqlite3_bind_text(st.s, 1, key.data(), int(key.size()), SQLITE_TRANSIENT);
  if (sqlite3_step(st.s) != SQLITE_ROW) return false;
  const unsigned char* text = sqlite3_column_text(st.s, 0);
  int n = sqlite3_column_bytes(st.s, 0);
  value.assign(reinterpret_cast<const char*>(text), size_t(n));
  if (updated) *updated = sqlite3_column_int64(st.s, 1);
  return true;
}

void CacheStore::put(const std::string& key, const std::string& value, bool durable) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!db_) return;
  if (durable) exec(db_, "PRAGMA synchronous=FULL");
  {
    Stmt st(db_, "INSERT OR REPLACE INTO entries(key, value, updated) VALUES(?1, ?2, ?3)");
    if (st) {
      sqlite3_bind_text(st.s, 1, key.data(), int(key.size()), SQLITE_TRANSIENT);
      sqlite3_bind_text(st.s, 2, value.data(), int(value.size()), SQLITE_TRANSIENT);
      sqlite3_bind_int64(st.s, 3, int64_t(std::time(nullptr)));
      if (sqlite3_step(st.s) != SQLITE_DONE) LOGW("cache write failed");
    }
  }
  if (durable) exec(db_, "PRAGMA synchronous=NORMAL");
}

void CacheStore::erase(const std::string& key) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!db_) return;
  Stmt st(db_, "DELETE FROM entries WHERE key = ?1");
  sqlite3_bind_text(st.s, 1, key.data(), int(key.size()), SQLITE_TRANSIENT);
  sqlite3_step(st.s);
}

void CacheStore::erasePrefixed(const std::string& prefix) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!db_) return;
  Stmt st(db_, "DELETE FROM entries WHERE substr(key, 1, ?2) = ?1");
  sqlite3_bind_text(st.s, 1, prefix.data(), int(prefix.size()), SQLITE_TRANSIENT);
  sqlite3_bind_int(st.s, 2, int(prefix.size()));
  sqlite3_step(st.s);
}

bool CacheStore::with(const std::function<void(sqlite3*)>& fn) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!db_) return false;
  fn(db_);
  return true;
}

int64_t CacheStore::count() {
  std::lock_guard<std::mutex> lock(mu_);
  if (!db_) return 0;
  Stmt st(db_, "SELECT count(*) FROM entries");
  return st && sqlite3_step(st.s) == SQLITE_ROW ? sqlite3_column_int64(st.s, 0) : 0;
}

}  // namespace mt::media
