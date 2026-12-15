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
//
// A playback that never sent its stop (a crash, a dead battery, no network
// at the end) needs more than the rule above. Jellyfin keeps the session
// playing and moves its position on by itself, a second each second, until
// the session has had no report for five minutes (the idle check runs every
// five). Then it stops the item at that made-up position, saved with the
// stop's date: minutes past where it was left, or past 90% and so played
// and out of Continue Watching. That date is later than this device's last
// save, so the rule above would take the server's copy. So each playback
// the server heard start is kept in the store (OpenPlaybacks) until the
// server takes its stop. One still there at the next sync gets its stop
// sent with the last position this device saw, then its user data put
// right (recoverPlaybacks), unless the server's copy shows it was played
// somewhere else since (planRecovery).
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "media/cache_store.h"
#include "media/model.h"
#include "media/offline_store.h"
#include "net/http.h"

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

// A playback the server heard start and has not heard stop.
struct OpenPlayback {
  std::string itemId, mediaSourceId, playSessionId;
  double runtime = 0;      // seconds, 0 if unknown
  bool wasPlayed = false;  // played before it started (a rewatch)
  double position = 0;     // the last position this device saw
  int64_t updated = 0;     // when, Unix milliseconds
};

struct RecoveryPlan {
  bool stop = false;     // send the missing stop, then this state:
  bool played = false;
  double position = 0;
};

// The server stops an idle session 5 to 10 minutes after its last report
// and moves the position by at most the time since. A server copy outside
// that came from somewhere else (another device, a later play).
constexpr int64_t kRecoveryWindowMs = 11 * 60 * 1000;
constexpr double kRecoverySlack = 30;  // seconds: report lag, clocks
RecoveryPlan planRecovery(const OpenPlayback& o, const ServerUserData& server);

// The open playbacks, kept under one store key per user. Each write is
// durable. Thread safe.
class OpenPlaybacks {
 public:
  OpenPlaybacks(CacheStore* store, std::string key);
  // A start report went out (replaces an older one of the same item).
  void begin(const OpenPlayback& o);
  void progress(const std::string& itemId, double position);
  // The server took the stop, or there is nothing left to send.
  void end(const std::string& itemId);
  std::vector<OpenPlayback> all() const;

 private:
  void write();  // with mu_ held
  CacheStore* store_;
  std::string key_;
  mutable std::mutex mu_;
  std::vector<OpenPlayback> list_;
};

// Sends the stop each open playback missed and puts its user data right,
// with the local row to match. `live` are items playing now: left alone.
// False if the server could not be reached (the rest stay for next time).
using SendFn = std::function<net::Response(const std::string& method, const std::string& path,
                                           const std::string& body)>;
bool recoverPlaybacks(OpenPlaybacks& open, LocalStates& states, const std::string& userId,
                      const std::vector<std::string>& live, const SendFn& send);

}  // namespace mt::media
