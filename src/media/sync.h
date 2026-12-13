// Watch progress made on this device, and how it goes back to the server.
//
// Every position save and played change is written to the local store at
// once (LocalStates) and marked dirty. Offline pages show it straight away.
// When the server answers again, each dirty item is compared with the
// server's copy and the merge below is sent; the row stays dirty until the
// server has it, so nothing is lost to a kill, a power cut or a failed
// request.
//
// Conflict rule (planSync):
//  - Played is never taken away: played on either side stays played. An
//    item marked unwatched offline stays watched if the server says so.
//  - The resume position with the later time wins: the local save time
//    against the server's last played date.
//  - Except when the server counts the item as played and this device
//    does not: then the server's position stands. Jellyfin counts a stop
//    past 90% as played and drops its resume point; sending the local
//    position back would put a finished item in Continue Watching. A
//    rewatch keeps the item played here (savePosition keeps the flag), so
//    its newer position still goes up. Finishing saves position 0.
//  - Nothing is sent when the server already agrees (within a second).
#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "media/cache_store.h"
#include "media/model.h"
#include "media/offline_store.h"

namespace mt::media {

struct ServerUserData {
  bool played = false;
  double position = 0;     // seconds
  int64_t lastPlayed = 0;  // Unix milliseconds, 0 if never
};

struct SyncPlan {
  bool send = false;
  bool played = false;
  double position = 0;
};

SyncPlan planSync(const LocalState& local, const ServerUserData& server);

// "2026-12-04T20:12:33.1234567Z" to Unix milliseconds (0 if it does not
// parse), and back.
int64_t parseIsoMs(const std::string& s);
std::string isoFromMs(int64_t ms);

// The user_state table with a copy in memory. Thread safe.
class LocalStates {
 public:
  explicit LocalStates(CacheStore* store);

  bool get(const std::string& itemId, LocalState& out) const;
  // Saves now (durable) and marks dirty (web videos stay clean).
  void save(const std::string& itemId, double position, bool played);
  std::vector<LocalState> dirty() const;
  void markSynced(const std::string& itemId, int64_t updated);
  // Drops a clean row (the server copy took over).
  void forget(const std::string& itemId);
  // Puts the local position and played state on `item` if there is one.
  // With `dirtyOnly`, only state the server does not have yet.
  void apply(Item& item, bool dirtyOnly) const;
  uint64_t version() const { return version_; }

 private:
  CacheStore* store_;
  mutable std::mutex mu_;
  std::map<std::string, LocalState> rows_;
  uint64_t version_ = 1;
};

}  // namespace mt::media
