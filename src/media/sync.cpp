#include "media/sync.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>

#include "media/media_url.h"

namespace mt::media {

SyncPlan planSync(const LocalState& l, const ServerUserData& s) {
  SyncPlan p;
  p.played = s.played || l.played;
  bool localNewer = l.updated > s.lastPlayed;
  p.position = localNewer ? l.position : s.position;
  // Played on the server but not here: this device never saw it finish
  // (the server counted a stop past 90% as played) or it was marked
  // watched somewhere else. Its position here is no resume point.
  if (s.played && !l.played) p.position = s.position;
  p.send = p.played != s.played || std::fabs(p.position - s.position) > 1.0;
  return p;
}

int64_t parseIsoMs(const std::string& s) {
  int y, mo, d, h, mi;
  double sec;
  if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%lf", &y, &mo, &d, &h, &mi, &sec) != 6) return 0;
  std::tm t{};
  t.tm_year = y - 1900;
  t.tm_mon = mo - 1;
  t.tm_mday = d;
  t.tm_hour = h;
  t.tm_min = mi;
  t.tm_sec = 0;
  return int64_t(timegm(&t)) * 1000 + int64_t(sec * 1000.0);
}

std::string isoFromMs(int64_t ms) {
  std::time_t t = std::time_t(ms / 1000);
  std::tm tm{};
  gmtime_r(&t, &tm);
  char buf[64];
  std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                tm.tm_hour, tm.tm_min, tm.tm_sec, int(ms % 1000));
  return buf;
}

static int64_t nowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

LocalStates::LocalStates(CacheStore* store) : store_(store) {
  for (auto& l : offline_store::loadStates(*store_)) rows_[l.itemId] = l;
}

bool LocalStates::get(const std::string& id, LocalState& out) const {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = rows_.find(id);
  if (it == rows_.end()) return false;
  out = it->second;
  return true;
}

void LocalStates::save(const std::string& id, double position, bool played) {
  LocalState l;
  l.itemId = id;
  l.position = position;
  l.played = played;
  // Web videos have no server to send their progress to.
  l.dirty = !isWebId(id);
  {
    std::lock_guard<std::mutex> lock(mu_);
    // Strictly later than the last save, so markSynced can tell them apart.
    int64_t prev = rows_.count(id) ? rows_[id].updated : 0;
    l.updated = std::max(nowMs(), prev + 1);
    rows_[id] = l;
    ++version_;
  }
  offline_store::saveState(*store_, l);
}

std::vector<LocalState> LocalStates::dirty() const {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<LocalState> out;
  for (auto& [id, l] : rows_)
    if (l.dirty) out.push_back(l);
  return out;
}

void LocalStates::markSynced(const std::string& id, int64_t updated) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = rows_.find(id);
    if (it == rows_.end() || it->second.updated != updated) return;
    it->second.dirty = false;
  }
  offline_store::markSynced(*store_, id, updated);
}

void LocalStates::forget(const std::string& id) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = rows_.find(id);
    if (it == rows_.end() || it->second.dirty) return;
    rows_.erase(it);
    ++version_;
  }
  offline_store::eraseState(*store_, id);
}

void LocalStates::apply(Item& item, bool dirtyOnly) const {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = rows_.find(item.id);
  if (it == rows_.end() || (dirtyOnly && !it->second.dirty)) return;
  const LocalState& l = it->second;
  item.user.played = l.played;
  item.user.position = l.position;
  item.user.playedPercent = item.runtime > 0 ? std::min(100.0, l.position / item.runtime * 100.0) : 0;
}

}  // namespace mt::media
