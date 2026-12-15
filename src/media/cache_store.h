// Local metadata store in SQLite. It keeps the last answer for every screen
// query (home, item details, library pages, search) so screens open at once
// and refresh behind. The offline library keeps its tables in the same file
// (see media/offline_store.h). Thread safe: one connection behind a mutex.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

struct sqlite3;

namespace mt::media {

class CacheStore {
 public:
  CacheStore() = default;
  ~CacheStore();
  CacheStore(const CacheStore&) = delete;
  CacheStore& operator=(const CacheStore&) = delete;

  // Creates the file and schema if needed. ":memory:" works for tests.
  bool open(const std::string& path);
  bool isOpen() const { return db_ != nullptr; }
  void close();

  // `updated` gets the Unix time the value was stored.
  bool get(const std::string& key, std::string& value, int64_t* updated = nullptr);
  // `durable`: synced to disk before it returns, so it survives power loss
  // (the store is in WAL mode with synchronous=NORMAL otherwise).
  void put(const std::string& key, const std::string& value, bool durable = false);
  void erase(const std::string& key);
  // Removes every key starting with `prefix`.
  void erasePrefixed(const std::string& prefix);
  int64_t count();

  // Runs `fn` with the connection while holding the lock. False if closed.
  bool with(const std::function<void(sqlite3*)>& fn);

  static constexpr int kSchemaVersion = 5;

 private:
  std::mutex mu_;
  sqlite3* db_ = nullptr;
};

}  // namespace mt::media
