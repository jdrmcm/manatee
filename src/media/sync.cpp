#include "media/sync.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "media/jellyfin_api.h"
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

RecoveryPlan planRecovery(const OpenPlayback& o, const ServerUserData& s) {
  RecoveryPlan p;
  if (s.lastPlayed > o.updated + kRecoveryWindowMs) return p;  // played since
  if (s.lastPlayed > o.updated) {
    // Changed after this device's last save: only the server's own clock
    // can have moved it, and only forward.
    double elapsed = double(s.lastPlayed - o.updated) / 1000.0;
    bool finished = s.played && s.position < 1;
    double reached = finished ? o.runtime * kMaxResumeShare : s.position;
    if (reached > o.position + elapsed + kRecoverySlack) return p;
    if (!finished && s.position < o.position - kRecoverySlack) return p;
  }
  p.stop = true;
  StopResult r = stopResult(o.position, o.runtime);
  p.played = o.wasPlayed || r == StopResult::Played;
  p.position = r == StopResult::Resume ? o.position : 0;
  return p;
}

namespace {

using nlohmann::json;

json toJson(const OpenPlayback& o) {
  return {{"item", o.itemId},          {"source", o.mediaSourceId}, {"session", o.playSessionId},
          {"runtime", o.runtime},      {"wasPlayed", o.wasPlayed},  {"position", o.position},
          {"updated", o.updated}};
}

}  // namespace

OpenPlaybacks::OpenPlaybacks(CacheStore* store, std::string key) : store_(store), key_(std::move(key)) {
  std::string s;
  if (!store_->get(key_, s)) return;
  json j = json::parse(s, nullptr, false);
  if (!j.is_array()) return;
  for (auto& e : j) {
    if (!e.is_object()) continue;
    OpenPlayback o;
    o.itemId = e.value("item", "");
    o.mediaSourceId = e.value("source", "");
    o.playSessionId = e.value("session", "");
    o.runtime = e.value("runtime", 0.0);
    o.wasPlayed = e.value("wasPlayed", false);
    o.position = e.value("position", 0.0);
    o.updated = e.value("updated", int64_t(0));
    if (!o.itemId.empty()) list_.push_back(o);
  }
}

void OpenPlaybacks::begin(const OpenPlayback& o) {
  std::lock_guard<std::mutex> lock(mu_);
  std::erase_if(list_, [&](const OpenPlayback& e) { return e.itemId == o.itemId; });
  list_.push_back(o);
  if (list_.back().updated == 0) list_.back().updated = nowMs();
  write();
}

void OpenPlaybacks::progress(const std::string& itemId, double position) {
  std::lock_guard<std::mutex> lock(mu_);
  for (auto& e : list_)
    if (e.itemId == itemId) {
      e.position = position;
      e.updated = nowMs();
      write();
    }
}

void OpenPlaybacks::end(const std::string& itemId) {
  std::lock_guard<std::mutex> lock(mu_);
  if (std::erase_if(list_, [&](const OpenPlayback& e) { return e.itemId == itemId; })) write();
}

std::vector<OpenPlayback> OpenPlaybacks::all() const {
  std::lock_guard<std::mutex> lock(mu_);
  return list_;
}

void OpenPlaybacks::write() {
  if (list_.empty()) {
    store_->erase(key_);
    return;
  }
  json j = json::array();
  for (auto& e : list_) j.push_back(toJson(e));
  store_->put(key_, j.dump(), true);
}

bool recoverPlaybacks(OpenPlaybacks& open, LocalStates& states, const std::string& userId,
                      const std::vector<std::string>& live, const SendFn& send) {
  for (const OpenPlayback& o : open.all()) {
    if (std::find(live.begin(), live.end(), o.itemId) != live.end()) continue;
    net::Response res = send("GET", "/UserItems/" + o.itemId + "/UserData?userId=" + userId, "");
    if (!res.error.empty() || res.status == 0 || res.status >= 500) return false;
    if (res.status == 404 || res.status == 400) {
      open.end(o.itemId);  // gone from the server
      continue;
    }
    json j = json::parse(res.body, nullptr, false);
    if (!j.is_object()) return false;
    ServerUserData sd;
    sd.played = j.value("Played", false);
    sd.position = jf::ticksToSeconds(j.value("PlaybackPositionTicks", int64_t(0)));
    if (auto d = j.find("LastPlayedDate"); d != j.end() && d->is_string()) sd.lastPlayed = parseIsoMs(*d);
    RecoveryPlan plan = planRecovery(o, sd);
    if (!plan.stop) {
      LOGI("SYNC open playback of %s: played elsewhere since, left as it is", o.itemId.c_str());
      open.end(o.itemId);
      continue;
    }
    // The stop ends the server's session and its clock; it also applies
    // the server's resume rule. The user data after it undoes what the
    // clock did (a played flag) and keeps the date of the last report.
    json stop = {{"ItemId", o.itemId},
                 {"MediaSourceId", o.mediaSourceId},
                 {"PlaySessionId", o.playSessionId},
                 {"PositionTicks", jf::secondsToTicks(o.position)}};
    net::Response sr = send("POST", "/Sessions/Playing/Stopped", stop.dump());
    if (sr.status == 0) return false;
    json data = {{"Played", plan.played},
                 {"PlaybackPositionTicks", jf::secondsToTicks(plan.position)},
                 {"LastPlayedDate", isoFromMs(o.updated)}};
    net::Response dr = send("POST", "/UserItems/" + o.itemId + "/UserData?userId=" + userId, data.dump());
    if (dr.status == 0) return false;
    if (!dr.ok()) LOGW("sync: could not update an item (%d %s)", dr.status, dr.error.c_str());
    LOGI("SYNC stopped an open playback of %s at %.0f s (server had %.0f s%s)", o.itemId.c_str(), o.position,
         sd.position, sd.played ? ", played" : "");
    // The local row says the same, unless it changed after this playback.
    LocalState l;
    if (!states.get(o.itemId, l) || l.updated <= o.updated + 5000) {
      states.save(o.itemId, plan.position, plan.played);
      if (states.get(o.itemId, l)) states.markSynced(o.itemId, l.updated);
    }
    open.end(o.itemId);
  }
  return true;
}

}  // namespace mt::media
