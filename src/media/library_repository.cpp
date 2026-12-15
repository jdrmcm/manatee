#include "media/library_repository.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <thread>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "media/jellyfin_api.h"
#include "media/media_url.h"
#include "media/offline_store.h"
#include "media/seerr_api.h"
#include "media/tracks.h"

namespace mt::media {

using nlohmann::json;

namespace {

constexpr int kProbeConnectMs = 2000, kProbeTotalMs = 3000;
#if !MANATEE_YOUTUBE
// This build plays media files and playlists by address, not web pages.
constexpr const char* kNoPages = "Only links to a media file or an HLS or DASH playlist work here";
#endif
constexpr int kHomeWaitMs = 400;     // first home answer waits this long for the server check
constexpr int kWatchSeconds = 20;    // offline: look for the server this often

int64_t steadyMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string randomHex(int n) {
  static std::mutex mu;
  static std::mt19937_64 rng{std::random_device{}()};
  std::lock_guard<std::mutex> lock(mu);
  const char* hex = "0123456789abcdef";
  std::string s;
  for (int i = 0; i < n; ++i) s += hex[rng() & 15];
  return s;
}

bool defaultRoute4() {
  std::ifstream f("/proc/net/route");
  std::string line;
  std::getline(f, line);  // header
  while (std::getline(f, line)) {
    std::istringstream ws(line);
    std::string iface, dest, gw;
    unsigned flags = 0;
    if (!(ws >> iface >> dest >> gw >> std::hex >> flags)) continue;
    if (iface != "lo" && dest == "00000000" && (flags & 1)) return true;
  }
  return false;
}

bool defaultRoute6() {
  std::ifstream f("/proc/net/ipv6_route");
  std::string dest, plen, src, splen, next, metric, ref, use, flags, iface;
  while (f >> dest >> plen >> src >> splen >> next >> metric >> ref >> use >> flags >> iface) {
    if (iface == "lo" || plen != "00") continue;
    if (dest == std::string(32, '0') && next != std::string(32, '0')) return true;
  }
  return false;
}

// "tmdb:movie:603" -> Movie, "603"; "tmdb:tv:1399:s2" -> Series, "1399", 2.
bool parseRequestId(const std::string& id, ItemKind& kind, std::string& tmdbId, int* season = nullptr) {
  if (!isRequestId(id)) return false;
  std::string rest = id.substr(5);
  if (rest.rfind("movie:", 0) == 0) {
    kind = ItemKind::Movie;
    rest = rest.substr(6);
  } else if (rest.rfind("tv:", 0) == 0) {
    kind = ItemKind::Series;
    rest = rest.substr(3);
  } else {
    return false;
  }
  size_t colon = rest.find(':');
  tmdbId = rest.substr(0, colon);
  if (season) {
    *season = -1;
    if (colon != std::string::npos && rest.compare(colon + 1, 1, "s") == 0) *season = std::atoi(rest.c_str() + colon + 2);
  }
  return !tmdbId.empty();
}

}  // namespace

bool LibraryRepository::hasNetworkRoute() { return defaultRoute4() || defaultRoute6(); }

LibraryRepository::LibraryRepository(Options o, CacheStore* store, net::Transport* transport, MainQueue* main,
                                     VolumeList* volumes)
    : opts_(std::move(o)), store_(store), transport_(transport), main_(main), volumes_(volumes) {
  prefs_ = opts_.prefs;
  states_ = std::make_unique<LocalStates>(store_);
  open_ = std::make_unique<OpenPlaybacks>(store_, "playing/" + opts_.session.userId);
  downloads_ = std::make_unique<DownloadManager>(store_, transport_, main_, volumes_, opts_.artDir,
                                                 opts_.folderPrefix);
  if (!opts_.volume.empty()) downloads_->setVolume(opts_.volume);
  offlineRepo_ = std::make_unique<OfflineRepository>(downloads_.get(), states_.get(), main_);
  downloads_->setWebAllowed(opts_.networkAllowed);
#if MANATEE_YOUTUBE
  if (opts_.tools) {
    ytdlp_ = std::make_unique<YtdlpSource>(opts_.tools);
    downloads_->setWebSource(ytdlp_.get());
  }
  YoutubeRepository::Hooks hooks;
  hooks.downloads = [this] { return downloads_->entries(); };
  hooks.overlay = [this](Item& it) { states_->apply(it, false); };
  hooks.offlineByChoice = [this] { return offline_ && manual_; };
  hooks.route = [] { return hasNetworkRoute(); };
  hooks.downloadDir = [this](const std::string& id) { return downloads_->folderOf(id); };
  hooks.auth = opts_.youtubeAuth;
  youtube_ = std::make_unique<YoutubeRepository>(store_, transport_, main_, opts_.networkAllowed, std::move(hooks));
  // A YouTube download keeps its first page of comments.
  downloads_->setWebExtras([this](const Item& item, const std::string& dir,
                                  const std::shared_ptr<std::atomic<bool>>& cancel) {
    if (isYoutubeId(item.id)) youtube_->saveComments(youtubeIdOf(item.id), dir, cancel);
  });
#endif
  if (opts_.session.valid()) {
    jfBase_ = std::make_shared<ServerBase>(opts_.session.serverUrl, opts_.session.localUrl);
    online_ = std::make_unique<JellyfinRepository>(opts_.session, store_, transport_, main_, 6, jfBase_);
    online_->playerReport = [this](const Playable& p) { return playerReport ? playerReport(p) : PlayerReport{}; };
    // Kept until the server has the stop; a sync pass sends it otherwise.
    online_->onStopReported = [this](const std::string& id, bool ok) {
      if (ok) open_->end(id);
      std::lock_guard<std::mutex> lock(liveMu_);
      if (auto it = std::find(stopping_.begin(), stopping_.end(), id); it != stopping_.end()) stopping_.erase(it);
    };
    authHeader_ = jf::authHeader(jf::deviceName(), opts_.session.deviceId, JellyfinRepository::kVersion,
                                 opts_.session.accessToken);
    net::Transport* t = transport_;
    std::weak_ptr<bool> alive = alive_;
    jfKeeper_ = std::make_shared<AddressKeeper>(
        jfBase_, opts_.session.serverId,
        [t](const std::string& base, int ms) { return jellyfinIdentity(*t, base, ms); },
        [this, alive] {
          main_->post([this, alive] {
            if (auto a = alive.lock(); a && *a) addressChanged();
          });
        });
    jfKeeper_->label = "jellyfin";
    std::weak_ptr<AddressKeeper> keeper = jfKeeper_;
    auto failed = [keeper](const std::string& url) {
      if (auto k = keeper.lock()) k->failed(url);
    };
    online_->onNetError = failed;
    downloads_->onNetError = failed;
  }
  sessionOk_ = online_ != nullptr;
  if (opts_.seerr.valid()) setSeerr(&opts_.seerr);
}

LibraryRepository::~LibraryRepository() {
#if MANATEE_YOUTUBE
  youtube_->stop();
  downloads_->setWebExtras(nullptr);
  youtube_.reset();
  downloads_->setWebSource(nullptr);
#endif
  seerrKeeper_.reset();
  jfKeeper_.reset();
  seerr_.reset();
  *alive_ = false;
  *cancel_ = true;
  stop_ = true;
  cv_.notify_all();
  watchCv_.notify_all();
  if (watcher_.joinable()) watcher_.join();
  bg_.clear();
}

// ---------------------------------------------------------------- mode

void LibraryRepository::start() {
  bool canProbe = online_ && opts_.networkAllowed;
  if (!canProbe) {
    // Nothing to reach: downloads only.
    offline_ = true;
    {
      std::lock_guard<std::mutex> lock(mu_);
      probeState_ = Probe::Unreachable;
    }
    LOGI("library: offline (%s)", opts_.networkAllowed ? "no session" : "network off");
    return;
  }
  if (!opts_.session.localUrl.empty()) jfKeeper_->start();
  if (seerrKeeper_ && seerr_ && !seerr_->base()->local().empty()) seerrKeeper_->start();
  if (!hasNetworkRoute()) {
    offline_ = downloads_->any();
    {
      std::lock_guard<std::mutex> lock(mu_);
      probeState_ = Probe::Unreachable;
    }
    LOGI("library: no network route%s", offline_ ? ", offline" : "");
  } else {
    startProbe();
  }
  watcher_ = std::thread([this] { watch(); });
}

void LibraryRepository::startProbe() {
  if (probing_.exchange(true)) return;
  std::weak_ptr<bool> alive = alive_;
  bg_.post([this, alive] {
    SubtitlePrefs prefs;
    Probe p = probe(prefs);
    // Apply first, then wake a waiting home answer, so the main thread
    // sees the new mode before it answers.
    main_->post([this, alive, p, prefs] {
      if (auto a = alive.lock(); a && *a) applyProbe(p, prefs);
    });
    {
      std::lock_guard<std::mutex> lock(mu_);
      probeState_ = p;
    }
    cv_.notify_all();
    probing_ = false;
  });
}

LibraryRepository::Probe LibraryRepository::probe(SubtitlePrefs& prefs) {
  if (!hasNetworkRoute()) return Probe::Unreachable;
  auto check = [this](const std::string& base, SubtitlePrefs& out) {
    net::Request r;
    r.url = base + "/Users/" + opts_.session.userId;
    r.headers = {authHeader_, "Accept: application/json"};
    r.connectTimeoutMs = kProbeConnectMs;
    r.timeoutMs = kProbeTotalMs;
    r.cancel = cancel_;
    auto t0 = steadyMs();
    net::Response res = transport_->send(r);
    LOGI("library: server check %d %s (%lld ms)", res.status, res.error.c_str(), (long long)(steadyMs() - t0));
    if (res.status == 401 || res.status == 403) return Probe::Unauthorized;
    if (!res.ok()) return Probe::Unreachable;
    json j = json::parse(res.body, nullptr, false);
    if (j.is_object())
      if (auto c = j.find("Configuration"); c != j.end() && c->is_object()) {
        out.language = c->value("SubtitleLanguagePreference", "");
        out.mode = c->value("SubtitleMode", "");
      }
    return Probe::Ok;
  };
  if (jfBase_->local().empty()) return check(jfBase_->url(), prefs);
  // With a local address, both are tried at the same time (the local one
  // answers in 0.4 s or is not used) and the first that answers decides:
  // a dead local address costs nothing, and a dead main one is not waited
  // for when the local one works.
  struct Race {
    std::mutex mu;
    std::condition_variable cv;
    bool mainDone = false, localDone = false;
    Probe main = Probe::Unreachable, local = Probe::Unreachable;
    SubtitlePrefs mainPrefs, localPrefs;
  };
  auto race = std::make_shared<Race>();
  std::string mainUrl = jfBase_->main();
  bg_.post([race, check, mainUrl] {
    SubtitlePrefs p;
    Probe r = check(mainUrl, p);
    std::lock_guard<std::mutex> lock(race->mu);
    race->mainDone = true;
    race->main = r;
    race->mainPrefs = p;
    race->cv.notify_all();
  });
  std::weak_ptr<AddressKeeper> keeper = jfKeeper_;
  bg_.post([this, race, check, keeper] {
    SubtitlePrefs p;
    Probe r = Probe::Unreachable;
    auto k = keeper.lock();
    if (k && !stop_ && k->proveLocal()) r = check(jfBase_->local(), p);
    std::lock_guard<std::mutex> lock(race->mu);
    race->localDone = true;
    race->local = r;
    race->localPrefs = p;
    race->cv.notify_all();
  });
  auto decided = [&] {
    bool mainOk = race->mainDone && race->main != Probe::Unreachable;
    bool localOk = race->localDone && race->local != Probe::Unreachable;
    return mainOk || localOk || (race->mainDone && race->localDone) || stop_;
  };
  std::unique_lock<std::mutex> lock(race->mu);
  race->cv.wait_for(lock, std::chrono::milliseconds(kProbeTotalMs + 1000), decided);
  if (race->mainDone && race->main != Probe::Unreachable) {
    prefs = race->mainPrefs;
    return race->main;
  }
  if (race->localDone && race->local != Probe::Unreachable) {
    prefs = race->localPrefs;
    return race->local;
  }
  return Probe::Unreachable;
}

void LibraryRepository::applyProbe(Probe p, const SubtitlePrefs& prefs) {
  if (p == Probe::Ok) {
    serverOk_ = true;
    bool wasSession = sessionOk_;
    sessionOk_ = true;
    if (!prefs.mode.empty() || !prefs.language.empty()) {
      prefs_ = prefs;
      if (onPrefs) onPrefs(prefs);
    }
    if (offline_ && !manual_) {
      goOnline();
    } else {
      downloads_->setServer(server());
      scheduleSync(0);
      if (!wasSession && onModeChange) onModeChange();
    }
    return;
  }
  serverOk_ = false;
  bool expired = p == Probe::Unauthorized && sessionOk_;
  if (p == Probe::Unauthorized) {
    LOGW("library: the session is no longer valid");
    sessionOk_ = false;
  }
  if (!offline_ && downloads_->any()) {
    goOffline(false);
  } else {
    downloads_->setServer({});
    if (expired && onModeChange) onModeChange();
  }
}

void LibraryRepository::goOffline(bool manual) {
  bool was = offline_;
  offline_ = true;
  manual_ = manual;
  ++gen_;
  ++ownVersion_;
  // By choice the network is fine: downloads carry on.
  downloads_->setServer(manual && serverOk_ ? server() : DownloadManager::Server{});
  LOGI("library: offline%s", manual ? " (by choice)" : "");
  if (onModeChange && (!was || manual)) onModeChange();
}

void LibraryRepository::goOnline() {
  offline_ = false;
  manual_ = false;
  ++gen_;
  ++ownVersion_;
  downloads_->setServer(server());
  scheduleSync(0);
  LOGI("library: online");
  if (onModeChange) onModeChange();
}

void LibraryRepository::setOffline(bool on) {
  if (on) {
    if (!offline_ || !manual_) goOffline(true);
    return;
  }
  if (!online_ || !opts_.networkAllowed) return;
  if (serverOk_ && sessionOk_) {
    goOnline();
  } else {
    manual_ = false;
    startProbe();
  }
}

DownloadManager::Server LibraryRepository::server() const {
  DownloadManager::Server s;
  if (!online_ || !opts_.networkAllowed) return s;
  s.url = jfBase_->url();
  s.userId = opts_.session.userId;
  s.deviceId = opts_.session.deviceId;
  s.authHeader = authHeader_;
  return s;
}

void LibraryRepository::watch() {
  std::unique_lock<std::mutex> lock(mu_);
  int64_t nextLook = steadyMs() + kWatchSeconds * 1000;
  while (!stop_) {
    // Sleep until a sync is due or it is time to look for the server.
    int64_t due = syncAt_;
    int64_t until = due > 0 ? std::min(due, nextLook) : nextLook;
    watchCv_.wait_for(lock, std::chrono::milliseconds(std::max<int64_t>(0, until - steadyMs())));
    if (stop_) break;
    int64_t now = steadyMs();
    lock.unlock();
    if (now >= nextLook) {
      nextLook = now + kWatchSeconds * 1000;
      // Radios off: no route, no socket, no cost.
      if (offline_ && !manual_ && sessionOk_ && hasNetworkRoute()) startProbe();
    }
    if (!offline_ || manual_) {
      int64_t at = syncAt_;
      if ((at > 0 && now >= at) || (now >= nextLook - kWatchSeconds * 1000 && serverOk_ && !states_->dirty().empty()))
        syncPass();
    }
    lock.lock();
  }
}

void LibraryRepository::scheduleSync(int delayMs) {
  if (!online_ || !opts_.networkAllowed) return;
  int64_t at = steadyMs() + delayMs;
  int64_t cur = syncAt_;
  if (cur == 0 || at < cur) syncAt_ = at;
  watchCv_.notify_all();
}

void LibraryRepository::syncNow() {
  syncAt_ = steadyMs();
  watchCv_.notify_all();
}

// Replays local progress to the server (see media/sync.h for the rule),
// then refreshes the downloaded items' user data.
void LibraryRepository::syncPass() {
  if (!online_ || syncing_.exchange(true)) return;
  syncAt_ = 0;
  const Session& s = opts_.session;
  auto send = [&](const std::string& method, const std::string& path, const std::string& body) {
    net::Request r;
    r.method = method;
    r.url = jfBase_->url() + path;
    r.headers = {authHeader_, "Accept: application/json"};
    if (!body.empty()) r.headers.push_back("Content-Type: application/json");
    r.body = body;
    r.timeoutMs = 10000;
    r.cancel = cancel_;
    return transport_->send(r);
  };
  int sent = 0, kept = 0;
  std::vector<std::string> live;
  {
    std::lock_guard<std::mutex> lock(liveMu_);
    live = live_;
    live.insert(live.end(), stopping_.begin(), stopping_.end());
  }
  // Stops the last run never sent first, so the rule below sees the
  // server's copy as it should be.
  bool reached = recoverPlaybacks(*open_, *states_, s.userId, live, send);
  for (const LocalState& l : reached ? states_->dirty() : std::vector<LocalState>{}) {
    net::Response res = send("GET", "/UserItems/" + l.itemId + "/UserData?userId=" + s.userId, "");
    if (!res.error.empty() || res.status == 0 || res.status >= 500) {
      reached = res.status != 0 && res.error.empty();
      break;
    }
    if (res.status == 404 || res.status == 400) {
      states_->markSynced(l.itemId, l.updated);  // gone from the server
      continue;
    }
    json j = json::parse(res.body, nullptr, false);
    if (!j.is_object()) break;
    ServerUserData sd;
    sd.played = j.value("Played", false);
    sd.position = jf::ticksToSeconds(j.value("PlaybackPositionTicks", int64_t(0)));
    if (auto d = j.find("LastPlayedDate"); d != j.end() && d->is_string()) sd.lastPlayed = parseIsoMs(*d);
    SyncPlan plan = planSync(l, sd);
    if (plan.send) {
      json body = {{"Played", plan.played}, {"PlaybackPositionTicks", jf::secondsToTicks(plan.position)}};
      if (l.updated > sd.lastPlayed) body["LastPlayedDate"] = isoFromMs(l.updated);
      net::Response pr = send("POST", "/UserItems/" + l.itemId + "/UserData?userId=" + s.userId, body.dump());
      if (!pr.ok()) {
        LOGW("sync: could not update an item (%d %s)", pr.status, pr.error.c_str());
        if (pr.status == 0) {
          reached = false;
          break;
        }
        continue;
      }
      ++sent;
    } else {
      ++kept;
    }
    states_->markSynced(l.itemId, l.updated);
  }
  if (reached) clearStaleResumes(send);
  // Fresh user data for what is downloaded, so offline pages start from
  // the server's state next time.
  std::vector<DownloadEntry> entries = downloads_->entries();
  std::vector<std::string> ids;
  for (auto& e : entries)
    if (!isWebId(e.item.id)) ids.push_back(e.item.id);
  for (auto& m : downloads_->meta())
    if (m.kind == ItemKind::Series) ids.push_back(m.id);
  // Downloads from before library ids were kept: look them up once.
  std::set<std::string> missing;
  for (auto& e : entries)
    if (e.item.libraryId.empty() && !isWebId(e.item.id)) missing.insert(jf::libraryKey(e.item));
  for (const std::string& key : missing) {
    if (!reached) break;
    std::string lib;
    if (!store_->get("libof/" + key, lib) || lib.empty()) {
      net::Response res = send("GET", jf::ancestorsPath(key, s.userId), "");
      if (!res.ok()) {
        reached = res.status != 0;
        continue;
      }
      lib = jf::parseLibraryId(json::parse(res.body, nullptr, false));
      if (!lib.empty()) store_->put("libof/" + key, lib);
    }
    if (!lib.empty()) downloads_->setLibrary(key, lib);
  }
  int refreshed = 0;
  for (size_t i = 0; reached && i < ids.size(); i += 50) {
    std::string list;
    for (size_t k = i; k < ids.size() && k < i + 50; ++k) list += (list.empty() ? "" : ",") + ids[k];
    net::Response res = send("GET", "/Items?userId=" + s.userId + "&ids=" + list + "&fields=" + jf::kListFields, "");
    if (!res.ok()) break;
    json j = json::parse(res.body, nullptr, false);
    if (j.is_discarded()) break;
    for (auto& it : jf::parseItems(j)) {
      LocalState l;
      if (states_->get(it.id, l) && l.dirty) continue;
      downloads_->updateItem(it);
      states_->forget(it.id);
      ++refreshed;
    }
  }
  if (sent || kept) LOGI("SYNC sent %d, already current %d, refreshed %d", sent, kept, refreshed);
  syncing_ = false;
  if (!reached) {
    scheduleSync(kWatchSeconds * 1000);
    return;
  }
  std::weak_ptr<bool> alive = alive_;
  main_->post([this, alive] {
    if (auto a = alive.lock(); a && *a) ++ownVersion_;
  });
}

// Once per user. Before the resume rule, a stop past 90% stayed unplayed
// here while the server counted it as played, and the sync then sent the
// position back: a finished item with a resume point, listed in Continue
// Watching on every client. This clears those, but only where the server's
// position is this device's own unplayed save and past 90%, a place the
// server never keeps a resume point itself. Resume points from other
// devices and rewatches (played here) stay.
template <class Send>
void LibraryRepository::clearStaleResumes(Send& send) {
  const std::string& user = opts_.session.userId;
  std::string key = "resumefix/" + user, done;
  if (store_->get(key, done) && done == "1") return;
  net::Response res = send("GET", "/UserItems/Resume?userId=" + user + "&limit=200&mediaTypes=Video", "");
  if (!res.ok()) return;
  json j = json::parse(res.body, nullptr, false);
  if (!j.is_object()) return;
  bool all = true;
  int cleared = 0;
  for (const Item& it : jf::parseItems(j)) {
    if (!it.user.played || it.runtime <= 0 || it.user.position < it.runtime * kMaxResumeShare) continue;
    LocalState l;
    if (!states_->get(it.id, l) || l.played || l.dirty || std::fabs(l.position - it.user.position) > 1.0) continue;
    json body = {{"Played", true}, {"PlaybackPositionTicks", 0}};
    if (!send("POST", "/UserItems/" + it.id + "/UserData?userId=" + user, body.dump()).ok()) {
      all = false;
      continue;
    }
    states_->save(it.id, 0, true);
    if (states_->get(it.id, l)) states_->markSynced(it.id, l.updated);
    ++cleared;
  }
  if (cleared) LOGI("SYNC cleared %d stale resume points", cleared);
  if (all) store_->put(key, "1");
}

// ---------------------------------------------------------------- routing

Repository& LibraryRepository::src() {
  if (offline_ || !online_) return *offlineRepo_;
  return *online_;
}

const Repository& LibraryRepository::src() const {
  if (offline_ || !online_) return *offlineRepo_;
  return *online_;
}

template <class T>
Callback<T> LibraryRepository::guard(Callback<T> cb, std::function<void(T&)> fix) {
  uint64_t gen = gen_;
  bool wasOnline = !offline_ && online_;
  std::weak_ptr<bool> alive = alive_;
  return [this, alive, gen, cb, fix, wasOnline](const Result<T>& r) {
    auto a = alive.lock();
    if (!a || !*a || gen != gen_) return;  // from the other mode
    if (wasOnline && r.final && !r.ok && !offline_ && downloads_->any() && !online_->reachable()) startProbe();
    if (!fix || !r.ok) return cb(r);
    Result<T> copy = r;
    fix(copy.value);
    cb(copy);
  };
}

void LibraryRepository::home(Callback<Home> cb) {
  auto fix = [this](Home& h) {
    if (offline_) return;
    for (auto& f : h.featured) overlay(f);
    for (auto& row : h.rows) {
      for (auto& it : row.items) overlay(it);
      // Local progress can finish an item (or move it before 5%) before
      // the server hears of it. A played item with a resume point stays:
      // the server lists those for a rewatch.
      if (row.kind == RowKind::ContinueWatching)
        std::erase_if(row.items, [](const Item& it) { return !resumePoint(it.user.position, it.runtime); });
    }
    std::erase_if(h.rows, [](const Row& r) { return r.kind == RowKind::ContinueWatching && r.items.empty(); });
  };
  bool pending;
  {
    std::lock_guard<std::mutex> lock(mu_);
    pending = probeState_ == Probe::Pending;
  }
  if (!offline_ && online_ && pending && downloads_->any()) {
    // Give the server check a moment, so a dead network opens on the
    // downloads instead of flipping a moment later.
    std::weak_ptr<bool> alive = alive_;
    bg_.post([this, alive, cb, fix] {
      {
        std::unique_lock<std::mutex> lock(mu_);
        cv_.wait_for(lock, std::chrono::milliseconds(kHomeWaitMs), [this] { return probeState_ != Probe::Pending || stop_; });
      }
      main_->post([this, alive, cb, fix] {
        auto a = alive.lock();
        if (!a || !*a) return;
        bool still;
        {
          std::lock_guard<std::mutex> lock(mu_);
          still = probeState_ == Probe::Pending;
        }
        // No answer yet: a dead network looks like this. Open on the
        // downloads; if the server answers later, the page moves online.
        if (still && !offline_ && downloads_->any()) {
          LOGI("library: no answer yet, opening the downloads");
          goOffline(false);
        }
        src().home(guard<Home>(cb, fix));
      });
    });
    return;
  }
  src().home(guard<Home>(cb, fix));
}

template <class T>
void LibraryRepository::fail(const Callback<T>& cb, const std::string& error) {
  std::weak_ptr<bool> alive = alive_;
  Result<T> r;
  r.error = error;
  main_->post([alive, cb, r] {
    if (auto a = alive.lock(); a && *a) cb(r);
  });
}

void LibraryRepository::item(const std::string& id, Callback<Item> cb) {
  if (isWebId(id)) {
    // Only downloaded web videos are known by id.
    for (auto& e : downloads_->entries())
      if (e.item.id == id) {
        Result<Item> r;
        r.ok = true;
        r.value = e.item;
        states_->apply(r.value, false);
        std::weak_ptr<bool> alive = alive_;
        main_->post([alive, cb, r] {
          if (auto a = alive.lock(); a && *a) cb(r);
        });
        return;
      }
    return fail(cb, "not downloaded");
  }
  ItemKind kind;
  std::string tmdbId;
  if (parseRequestId(id, kind, tmdbId)) {
    if (!canRequest()) return fail(cb, "Seerr not available");
    return seerr_->item(kind, tmdbId, guard<Item>(cb));
  }
  bool on = !offline_ && online_;
  src().item(id, guard<Item>(cb, [this, on](Item& it) {
    if (!on) return;
    if (downloads_->has(it.id)) downloads_->updateItem(it);
    overlay(it);
  }));
}

void LibraryRepository::seasons(const std::string& seriesId, Callback<std::vector<Item>> cb) {
  ItemKind kind;
  std::string tmdbId;
  if (parseRequestId(seriesId, kind, tmdbId)) {
    if (!canRequest()) return fail(cb, "Seerr not available");
    return seerr_->seasons(tmdbId, guard<std::vector<Item>>(cb));
  }
  src().seasons(seriesId, guard<std::vector<Item>>(cb));
}

void LibraryRepository::episodes(const std::string& seriesId, const std::string& seasonId,
                                 Callback<std::vector<Item>> cb) {
  ItemKind kind;
  std::string tmdbId;
  int season = -1;
  if (parseRequestId(seasonId, kind, tmdbId, &season)) {
    if (!canRequest() || season < 0) return fail(cb, "Seerr not available");
    return seerr_->episodes(tmdbId, season, guard<std::vector<Item>>(cb));
  }
  src().episodes(seriesId, seasonId, guard<std::vector<Item>>(cb, [this](std::vector<Item>& v) {
    if (!offline_)
      for (auto& it : v) overlay(it);
  }));
}

void LibraryRepository::nextUp(const std::string& seriesId, Callback<Item> cb) {
  if (isRequestId(seriesId)) return fail(cb, "not in the library");
  src().nextUp(seriesId, guard<Item>(cb, [this](Item& it) {
    if (!offline_) overlay(it);
  }));
}

void LibraryRepository::nextEpisode(const Item& episode, Callback<Item> cb) {
  // A downloaded episode plays on into the next downloaded one when
  // offline; online the server says what is next.
  src().nextEpisode(episode, guard<Item>(cb));
}

void LibraryRepository::libraryPage(const LibraryQuery& q, Callback<ItemPage> cb) {
  src().libraryPage(q, guard<ItemPage>(cb, [this](ItemPage& p) {
    if (!offline_)
      for (auto& it : p.items) overlay(it);
  }));
}

void LibraryRepository::genres(const std::string& libraryId, Callback<std::vector<std::string>> cb) {
  src().genres(libraryId, guard<std::vector<std::string>>(cb));
}

TrackPrefs LibraryRepository::trackPrefs(const std::string& scope) const {
  if (scope.empty() || !store_) return {};
  return offline_store::loadTrackPrefs(*store_, scope);
}

void LibraryRepository::setTrackPrefs(const std::string& scope, const TrackPrefs& prefs) {
  if (scope.empty() || !store_) return;
  offline_store::saveTrackPrefs(*store_, scope, prefs);
}

void LibraryRepository::languages(const std::string& libraryId, Callback<LibraryLanguages> cb) {
  // Offline: what the downloads from that library have.
  if (offline_ || !online_) {
    Result<LibraryLanguages> r;
    r.ok = true;
    for (auto& e : downloads_->entries()) {
      if (e.item.libraryId != libraryId || e.item.sources.empty()) continue;
      for (auto& st : e.item.sources[0].streams) {
        std::string l = normLang(st.language);
        auto& v = st.type == "Audio" ? r.value.audio : r.value.subtitles;
        if (!l.empty() && (st.type == "Audio" || st.type == "Subtitle") &&
            std::find(v.begin(), v.end(), l) == v.end())
          v.push_back(l);
      }
    }
    std::weak_ptr<bool> alive = alive_;
    main_->post([alive, cb, r] {
      if (auto a = alive.lock(); a && *a) cb(r);
    });
    return;
  }
  online_->languages(libraryId, guard<LibraryLanguages>(cb));
}

void LibraryRepository::search(const std::string& text, Callback<std::vector<SearchResult>> cb) {
  if (!canRequest()) return src().search(text, guard<std::vector<SearchResult>>(cb));
  // Library and Seerr in parallel. Library answers show as soon as they
  // come; Seerr's join them when they arrive. Main thread only, no lock.
  struct Shared {
    std::vector<SearchResult> lib;
    std::vector<Item> seerr;
    bool libOk = false, libFinal = false, seerrDone = false;
    std::string error;
  };
  auto sh = std::make_shared<Shared>();
  auto emit = [sh, cb] {
    Result<std::vector<SearchResult>> r;
    r.value = seerr::mergeSearch(sh->lib, sh->seerr);
    r.ok = sh->libOk || !sh->seerr.empty();
    r.final = sh->libFinal && sh->seerrDone;
    r.cached = !r.final;
    r.error = sh->error;
    cb(r);
  };
  src().search(text, guard<std::vector<SearchResult>>([sh, emit](const Result<std::vector<SearchResult>>& r) {
    if (r.ok) {
      sh->lib = r.value;
      sh->libOk = true;
    } else if (r.final && !r.cached) {
      sh->error = r.error;
    }
    if (r.final) sh->libFinal = true;
    if (r.ok || r.final) emit();
  }));
  seerr_->search(text, guard<std::vector<Item>>([sh, emit](const Result<std::vector<Item>>& r) {
    if (r.ok) sh->seerr = r.value;
    sh->seerrDone = true;
    if (sh->libOk || sh->libFinal) emit();
  }));
}

void LibraryRepository::finishPlayable(Playable& p, bool fromServer) {
  // Local progress the server does not have yet wins.
  states_->apply(p.item, !p.local || !offline_);
  if (!fromServer) {
    const Item& it = p.item;
    p.startPosition = 0;
    if (resumable(it))
      p.startPosition = it.user.position;
  } else {
    LocalState l;
    if (states_->get(p.item.id, l) && l.dirty)
      p.startPosition = !l.played && resumePoint(l.position, p.item.runtime) ? l.position : 0;
  }
  // Audio and subtitles: the user's pick for this show or movie, else the
  // library's default, else the server's preference.
  if (p.item.libraryId.empty()) {
    std::string key = jf::libraryKey(p.item);
    if (store_) store_->get("libof/" + key, p.item.libraryId);
    for (auto& m : downloads_->meta())
      if (p.item.libraryId.empty() && m.id == key) p.item.libraryId = m.libraryId;
  }
  chooseTracks(p, prefs_, trackPrefs(libraryScope(p.item.libraryId)), trackPrefs(ownScope(p.item)));
  LOGI("tracks: library %s, audio '%s', subtitles '%s'%s, external %d, off %d", p.item.libraryId.empty() ? "?" : "known",
       p.audioLanguage.c_str(), p.subtitleTrack.c_str(), p.subtitleSigns ? " (signs)" : "", p.selectSubtitle,
       p.subtitlesOff ? 1 : 0);
}

void LibraryRepository::playable(const Item& item, Callback<Playable> cb) {
  // A downloaded file plays from disk, online or not.
  Playable local;
  if (downloads_->localPlayable(item.id, local)) {
    // Online, the page's copy has the server's latest user data.
    if (!offline_ && online_) local.item.user = item.user;
    local.playSessionId = randomHex(32);
    finishPlayable(local, false);
#if MANATEE_YOUTUBE
    // YouTube videos played here make the YouTube tab's Watched row.
    if (isYoutubeId(item.id) && youtube_) youtube_->remember(local.item);
#endif
    Result<Playable> r;
    r.ok = true;
    r.value = std::move(local);
    std::weak_ptr<bool> alive = alive_;
    main_->post([alive, cb, r] {
      if (auto a = alive.lock(); a && *a) cb(r);
    });
    return;
  }
  if (isWebId(item.id)) return webPlayable(item, cb);
  if (offline_ || !online_) return offlineRepo_->playable(item, cb);
  online_->playable(item, guard<Playable>(cb, [this](Playable& p) { finishPlayable(p, true); }));
}

void LibraryRepository::forgetResolve(const std::string& id) {
#if MANATEE_YOUTUBE
  std::lock_guard<std::mutex> lock(webMu_);
  webCache_.erase(id);
#endif
}

#if MANATEE_YOUTUBE

bool LibraryRepository::cachedWeb(const std::string& id, WebVideo& out) {
  std::lock_guard<std::mutex> lock(webMu_);
  auto it = webCache_.find(id);
  // Stream addresses last hours; a few minutes leaves a wide margin.
  if (it == webCache_.end() || steadyMs() - it->second.first > 10 * 60 * 1000) return false;
  out = it->second.second;
  return true;
}

// YouTube answers 403 to a stream address for the first second or two
// after yt-dlp got it (seen December 2026), and mpv does not try again on
// a 403. Ask for its first byte until it answers, for up to 8 s.
void LibraryRepository::waitStreamReady(const WebVideo& v) {
  if (v.videoUrl.find("googlevideo.com/") == std::string::npos) return;
  int64_t t0 = steadyMs();
  for (int i = 0; i < 16 && !stop_; ++i) {
    net::Request r;
    r.url = v.videoUrl;
    r.headers = v.headers;
    r.headers.push_back("Range: bytes=0-0");
    r.connectTimeoutMs = 3000;
    r.timeoutMs = 5000;
    r.cancel = cancel_;
    net::Response res = transport_->send(r);
    if (res.ok()) {
      if (i > 0) LOGI("yt-dlp: stream answers after %lld ms", (long long)(steadyMs() - t0));
      return;
    }
    if (res.status != 403) return;  // something else: let the player say
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }
  LOGW("yt-dlp: the stream still refuses after %lld ms", (long long)(steadyMs() - t0));
}

#endif  // MANATEE_YOUTUBE

void LibraryRepository::webPlayable(const Item& item, Callback<Playable> cb) {
  if (!opts_.networkAllowed) return fail(cb, "Network is off");
  bool direct = item.id.rfind("web:url:", 0) == 0;
#if MANATEE_YOUTUBE
  if (!direct && !ytdlp_) return fail(cb, "yt-dlp is not installed");
#else
  if (!direct) return fail(cb, kNoPages);
#endif
  std::weak_ptr<bool> alive = alive_;
  bg_.post([this, alive, item, direct, cb] {
    Result<Playable> r;
    Playable& p = r.value;
    p.item = item;
    if (direct) {
      p.url = item.webUrl;
      r.ok = !p.url.empty();
    }
#if MANATEE_YOUTUBE
    else {
      WebVideo v;
      std::string error;
      bool cached = cachedWeb(item.id, v);
      if (cached || ytdlp_->resolve(item.webUrl, v, error, cancel_)) {
        if (!cached) {
          {
            std::lock_guard<std::mutex> lock(webMu_);
            webCache_[item.id] = {steadyMs(), v};
          }
          waitStreamReady(v);
        }
        p.url = v.videoUrl;
        p.audioUrl = v.audioUrl;
        p.headers = v.headers;
        std::string id = item.id;
        p.item = v.item;
        p.item.id = id;
        r.ok = true;
        if (isYoutubeId(id) && youtube_) {
          // The page's copy (its pictures, channel) with what yt-dlp knows
          // better (the length).
          Item seen = item;
          if (seen.runtime <= 0) seen.runtime = v.item.runtime;
          if (seen.name.empty()) seen.name = v.item.name;
          if (seen.channel.empty()) seen.channel = v.item.channel;
          if (seen.channelId.empty()) seen.channelId = v.item.channelId;
          if (!seen.thumb.valid()) seen.thumb = v.item.thumb;
          if (seen.views.empty()) seen.views = v.item.views;
          if (seen.published.empty()) seen.published = v.item.published;
          youtube_->remember(seen);
        }
      } else {
        r.error = error;
      }
    }
#endif
    p.playSessionId = randomHex(32);
    main_->post([this, alive, cb, r]() mutable {
      auto a = alive.lock();
      if (!a || !*a) return;
      if (r.ok) {
        // Resume from this device's own progress.
        Item& it = r.value.item;
        states_->apply(it, false);
        if (resumable(it))
          r.value.startPosition = it.user.position;
      }
      cb(r);
    });
  });
}

void LibraryRepository::lookupUrl(const std::string& text, Callback<Item> cb) {
  MediaUrl u = classifyUrl(text);
  if (!u.valid()) return fail(cb, "Not a web address");
  if (u.kind == UrlKind::File || u.kind == UrlKind::Manifest) {
    Result<Item> r;
    r.ok = true;
    Item& it = r.value;
    it.id = directItemId(u.url);
    it.kind = ItemKind::Video;
    it.webUrl = u.url;
    std::string path = u.url.substr(0, u.url.find_first_of("?#"));
    it.name = path.substr(path.rfind('/') + 1);
    MediaSource src;
    src.id = it.id;
    src.container = u.ext;
    it.sources = {src};
    std::weak_ptr<bool> alive = alive_;
    main_->post([alive, cb, r] {
      if (auto a = alive.lock(); a && *a) cb(r);
    });
    return;
  }
#if MANATEE_YOUTUBE
  if (!opts_.networkAllowed) return fail(cb, "Network is off");
  if (!ytdlp_ || !opts_.tools->ready()) return fail(cb, "yt-dlp is not installed");
  std::weak_ptr<bool> alive = alive_;
  std::string url = u.url;
  bg_.post([this, alive, url, cb] {
    Result<Item> r;
    WebVideo v;
    if (ytdlp_->resolve(url, v, r.error, cancel_)) {
      r.ok = true;
      r.value = v.item;
      std::lock_guard<std::mutex> lock(webMu_);
      webCache_[v.item.id] = {steadyMs(), v};
    }
    main_->post([this, alive, cb, r]() mutable {
      auto a = alive.lock();
      if (!a || !*a) return;
      if (r.ok) states_->apply(r.value, false);
      cb(r);
    });
  });
#else
  fail(cb, kNoPages);
#endif
}

void LibraryRepository::videoQualities(const Item& item, Callback<std::vector<VideoQuality>> cb) {
#if !MANATEE_YOUTUBE
  return fail(cb, "No sizes for this address");
#else
  if (!opts_.networkAllowed) return fail(cb, "Network is off");
  if (!ytdlp_ || !opts_.tools->ready()) return fail(cb, "yt-dlp is not installed");
  if (item.webUrl.empty() || item.id.rfind("web:url:", 0) == 0) return fail(cb, "No sizes for this address");
  std::weak_ptr<bool> alive = alive_;
  bg_.post([this, alive, item, cb] {
    Result<std::vector<VideoQuality>> r;
    WebVideo v;
    if (cachedWeb(item.id, v) || ytdlp_->resolve(item.webUrl, v, r.error, cancel_)) {
      r.ok = true;
      r.value = v.qualities;
      std::lock_guard<std::mutex> lock(webMu_);
      webCache_[item.id] = {steadyMs(), v};
    }
    main_->post([alive, cb, r] {
      if (auto a = alive.lock(); a && *a) cb(r);
    });
  });
#endif
}

bool LibraryRepository::hasLibraryDownloads() const {
  for (auto& e : downloads_->entries())
    if (!isWebId(e.item.id)) return true;
  return false;
}

ImageRequest LibraryRepository::image(const ImageRef& ref, int maxWidth) const {
  if (ref.itemId == "web") {
    // Web thumbnails: the stored copy of a download, else the address.
    ImageRequest r = offlineRepo_->image(ref, maxWidth);
    if (r.valid() || !opts_.networkAllowed) return r;
    r.key = "web/" + ref.tag;
    r.url = ref.tag;
    return r;
  }
  if (ref.itemId == "tmdb") {
    if (seerr_) return seerr_->image(ref, maxWidth);
    return {};
  }
  return src().image(ref, maxWidth);
}

ImageRequest LibraryRepository::trickplayTile(const Playable& p, int tile) const {
  if (p.local) return offlineRepo_->trickplayTile(p, tile);
  return src().trickplayTile(p, tile);
}

void LibraryRepository::reportStart(const Playable& p, double position, bool paused) {
  if (offline_ || !online_ || isWebId(p.item.id)) return;
  // Kept until the server takes the stop (see media/sync.h).
  OpenPlayback o;
  o.itemId = p.item.id;
  o.mediaSourceId = p.mediaSourceId;
  o.playSessionId = p.playSessionId;
  o.runtime = p.item.runtime;
  o.wasPlayed = p.item.user.played;
  o.position = position;
  open_->begin(o);
  {
    std::lock_guard<std::mutex> lock(liveMu_);
    if (std::find(live_.begin(), live_.end(), p.item.id) == live_.end()) live_.push_back(p.item.id);
  }
  online_->reportStart(p, position, paused);
}

void LibraryRepository::reportProgress(const Playable& p, double position, bool paused) {
  savePosition(p, position);
  if (!offline_ && online_ && !isWebId(p.item.id)) online_->reportProgress(p, position, paused);
}

void LibraryRepository::reportStop(const Playable& p, double position) {
  bool live;
  {
    std::lock_guard<std::mutex> lock(liveMu_);
    live = std::erase(live_, p.item.id) > 0;
  }
  if (live) open_->progress(p.item.id, position);
  // The resume rule (media/model.h). PlaybackSession tells the server
  // about a finish with setPlayed.
  StopResult r = stopResult(position, p.item.runtime);
  if (r == StopResult::Played)
    states_->save(p.item.id, 0, true);
  else
    savePosition(p, r == StopResult::NoResume ? 0 : position);
  if (!offline_ && online_ && !isWebId(p.item.id)) {
    if (live) {
      std::lock_guard<std::mutex> lock(liveMu_);
      stopping_.push_back(p.item.id);  // the sync leaves it to the report
    }
    online_->reportStop(p, position);
    scheduleSync(3000);
  }
  ++ownVersion_;
}

void LibraryRepository::savePosition(const Playable& p, double position) {
  // A clean row may be older than the item (finished on another device
  // since), so only an unsent change beats the item's own state.
  LocalState l;
  bool played = states_->get(p.item.id, l) && l.dirty ? l.played : p.item.user.played;
  states_->save(p.item.id, position, played);
  bool live;
  {
    std::lock_guard<std::mutex> lock(liveMu_);
    live = std::find(live_.begin(), live_.end(), p.item.id) != live_.end();
  }
  if (live) open_->progress(p.item.id, position);
}

void LibraryRepository::setPlayed(const std::string& itemId, bool played, Callback<UserState> cb) {
  states_->save(itemId, 0, played);
  if (!offline_ && online_ && !isWebId(itemId)) {
    online_->setPlayed(itemId, played, cb);
    scheduleSync(3000);
  } else {
    offlineRepo_->setPlayed(itemId, played, nullptr);
    if (cb) {
      Result<UserState> r;
      r.ok = true;
      r.value.played = played;
      std::weak_ptr<bool> alive = alive_;
      main_->post([alive, cb, r] {
        if (auto a = alive.lock(); a && *a) cb(r);
      });
    }
  }
}

uint64_t LibraryRepository::userDataVersion() const {
  uint64_t v = ownVersion_ + states_->version() + seerrBase_ + (seerr_ ? seerr_->version() : 0);
  if (offline_ || !online_) return v + downloads_->libraryVersion();
  return v + online_->userDataVersion();
}

bool LibraryRepository::reachable() const { return !offline_ && online_ && online_->reachable(); }

bool LibraryRepository::busy() const {
#if MANATEE_YOUTUBE
  if (youtube_ && youtube_->busy()) return true;
#endif
  return (online_ && online_->busy()) || (seerr_ && seerr_->busy()) || !bg_.idle();
}

void LibraryRepository::flush(int ms) {
  if (online_) online_->flush(ms);
}

// ---------------------------------------------------------------- downloads

bool LibraryRepository::canDownload() const {
  return online_ && sessionOk_ && opts_.networkAllowed && serverOk_ && (!offline_ || manual_);
}

void LibraryRepository::download(const Item& item) { downloadVideo(item, 0); }

void LibraryRepository::downloadVideo(const Item& item, int maxHeight) {
  if (isWebId(item.id)) {
    if (opts_.networkAllowed) downloads_->add(item, maxHeight);
    return;
  }
  if (canDownload()) downloads_->add(item);
}

void LibraryRepository::downloadSize(const Item& item, Callback<int64_t> cb) {
  if (!canDownload() || isWebId(item.id) || isRequestItem(item)) return fail(cb, "not available");
  online_->downloadSize(item, guard<int64_t>(cb));
}

void LibraryRepository::pauseDownload(const Item& item, bool pause) { downloads_->pause(item, pause); }

void LibraryRepository::removeDownload(const Item& item) { downloads_->remove(item); }

int LibraryRepository::removeWatchedDownloads() {
  return downloads_->removeIf([this](const DownloadEntry& e) {
    if (e.state != DownloadState::Done) return false;
    Item it = e.item;
    states_->apply(it, false);
    return it.user.played;
  });
}

DownloadInfo LibraryRepository::downloadInfo(const Item& item) const { return downloads_->info(item); }

std::vector<DownloadEntry> LibraryRepository::downloadEntries() const {
  std::vector<DownloadEntry> v = downloads_->entries();
  for (auto& e : v) {
    states_->apply(e.item, false);
    e.watched = e.item.user.played;
  }
  return v;
}

StorageInfo LibraryRepository::storage() const {
  StorageInfo s;
  downloads_->refreshVolumes();
  s.volumes = volumes_->list();
  std::string cur = downloads_->volume();
  bool found = false;
  for (auto& v : s.volumes)
    if (v.id == cur) {
      s.current = v;
      found = true;
    }
  if (!found) {
    // The chosen card is out.
    s.current.id = cur;
    s.current.label = "Card not found";
    s.current.removable = true;
    s.current.available = false;
    s.volumes.push_back(s.current);
  }
  for (auto& e : downloads_->entries())
    if (e.volumeId == cur) s.used += e.done + e.extra;
  return s;
}

void LibraryRepository::setDownloadVolume(const std::string& id) {
  Volume v;
  if (volumes_->find(id, v) && volumes_->prepare(v)) {
    downloads_->setVolume(v.id);
    downloads_->refreshVolumes();
    if (onVolumeChange) onVolumeChange(v.id);
  }
}

// ---------------------------------------------------------------- detail pages

void LibraryRepository::similar(const Item& item, Callback<std::vector<Item>> cb) {
  if (offline_ || !online_ || isRequestItem(item)) return fail(cb, "not available");
  online_->similar(item, guard<std::vector<Item>>(cb, [this](std::vector<Item>& v) {
    for (auto& it : v) overlay(it);
  }));
}

void LibraryRepository::extras(const Item& item, Callback<std::vector<Item>> cb) {
  if (offline_ || !online_ || isRequestItem(item)) return fail(cb, "not available");
  online_->extras(item, guard<std::vector<Item>>(cb));
}

void LibraryRepository::collection(const Item& item, Callback<Row> cb) {
  if (offline_ || !online_ || isRequestItem(item)) return fail(cb, "not available");
  online_->collection(item, guard<Row>(cb, [this](Row& r) {
    for (auto& it : r.items) overlay(it);
  }));
}

void LibraryRepository::person(const Person& p, Callback<Item> cb) {
  bool seerrPerson = p.id.rfind("tmdbp:", 0) == 0;
  if (seerrPerson && canRequest()) return seerr_->person(p.id.substr(6), guard<Item>(cb));
  if (!seerrPerson && !offline_ && online_) return online_->person(p, guard<Item>(cb));
  // Offline or without Seerr: what was stored when the page was last seen,
  // else the name and picture the cast list has.
  Result<Item> r;
  r.ok = true;
  r.cached = true;
  std::string s;
  std::string key = seerrPerson ? "seerr/person/" + p.id.substr(6) : "person/" + p.id;
  if (!(store_ && store_->get(key, s) && deserialize(s, r.value))) {
    r.value.id = p.id;
    r.value.kind = ItemKind::Person;
    r.value.name = p.name;
    r.value.primary = p.image;
  }
  std::weak_ptr<bool> alive = alive_;
  main_->post([alive, cb, r] {
    if (auto a = alive.lock(); a && *a) cb(r);
  });
}

void LibraryRepository::personItems(const Item& person, Callback<std::vector<Item>> cb) {
  if (!offline_ && online_)
    return online_->personItems(person, guard<std::vector<Item>>(cb, [this](std::vector<Item>& v) {
      for (auto& it : v) overlay(it);
    }));
  // Offline: the downloaded films and episodes they are in.
  Result<std::vector<Item>> r;
  r.ok = true;
  for (auto& e : downloads_->entries()) {
    if (isWebId(e.item.id)) continue;
    for (auto& p : e.item.people)
      if (p.id == person.id || p.name == person.name) {
        Item it = e.item;
        it.details.credit = p.type == "Actor" || p.type == "GuestStar" ? p.role : p.type;
        it.people.clear();
        states_->apply(it, false);
        r.value.push_back(std::move(it));
        break;
      }
  }
  std::stable_sort(r.value.begin(), r.value.end(), [](const Item& a, const Item& b) { return a.year > b.year; });
  std::weak_ptr<bool> alive = alive_;
  main_->post([alive, cb, r] {
    if (auto a = alive.lock(); a && *a) cb(r);
  });
}

void LibraryRepository::ratings(const Item& item, Callback<Ratings> cb) {
  if (!canRequest() || item.tmdbId.empty() || (item.kind != ItemKind::Movie && item.kind != ItemKind::Series))
    return fail(cb, "Seerr not available");
  seerr_->ratings(item.kind, item.tmdbId, guard<Ratings>(cb));
}

void LibraryRepository::recommended(const Item& item, Callback<std::vector<Item>> cb) {
  if (!canRequest() || item.tmdbId.empty() || (item.kind != ItemKind::Movie && item.kind != ItemKind::Series))
    return fail(cb, "Seerr not available");
  seerr_->recommended(item.kind, item.tmdbId, guard<std::vector<Item>>(cb));
}

void LibraryRepository::personCredits(const Item& person, Callback<std::vector<Item>> cb) {
  if (!canRequest() || person.tmdbId.empty()) return fail(cb, "Seerr not available");
  seerr_->credits(person.tmdbId, guard<std::vector<Item>>(cb));
}

// ---------------------------------------------------------------- requests

void LibraryRepository::setSeerr(const SeerrSession* s) {
  seerrKeeper_.reset();
  if (s && s != &opts_.seerr) opts_.seerr = *s;
  if (seerr_) seerrBase_ += seerr_->version();
  seerr_.reset();
  ++seerrBase_;  // screens refresh: rows, search and pages change
  if (!s || !s->valid()) return;
  seerr_ = std::make_unique<SeerrRepository>(*s, store_, transport_, main_);
  // An expired session links again with the Jellyfin session, as the
  // first link did, without asking. Worker thread.
  seerr_->relink = [this](SeerrSession& fresh) {
    if (!online_ || !opts_.networkAllowed) return false;
    SeerrServer server = probeSeerr(*transport_, fresh.url);
    if (!server.ok || !server.quickConnect) return false;
    std::string error;
    SeerrSession out;
    if (!linkSeerr(*transport_, server, opts_.session, out, error)) {
      LOGW("seerr: could not link again (%s)", error.c_str());
      return false;
    }
    fresh = out;
    return true;
  };
  seerr_->onSession = [this](const SeerrSession* fresh) {
    if (!fresh) ++ownVersion_;  // gone: Seerr parts leave the screens
    if (onSeerrSession) onSeerrSession(fresh);
  };
  makeSeerrKeeper();
}

void LibraryRepository::makeSeerrKeeper() {
  seerrKeeper_.reset();
  if (!seerr_) return;
  net::Transport* t = transport_;
  std::weak_ptr<bool> alive = alive_;
  seerrKeeper_ = std::make_shared<AddressKeeper>(
      seerr_->base(), opts_.seerr.fingerprint,
      [t](const std::string& base, int ms) { return seerrIdentity(*t, base, ms); },
      [this, alive] {
        main_->post([this, alive] {
          if (auto a = alive.lock(); a && *a && onAddressChange) onAddressChange();
        });
      });
  seerrKeeper_->label = "seerr";
  std::weak_ptr<AddressKeeper> keeper = seerrKeeper_;
  seerr_->onNetError = [keeper](const std::string& url) {
    if (auto k = keeper.lock()) k->failed(url);
  };
  if (!seerr_->base()->local().empty() && opts_.networkAllowed) seerrKeeper_->start();
}

// ---------------------------------------------------------------- addresses

void LibraryRepository::addressChanged() {
  // Transfers move to the address now in use (they resume with a range).
  if (!offline_ || (manual_ && serverOk_)) downloads_->setServer(server());
  if (onAddressChange) onAddressChange();
}

LibraryRepository::Addresses LibraryRepository::jellyfinAddresses() const {
  Addresses a;
  if (!jfBase_) return a;
  a.main = jfBase_->main();
  a.local = jfBase_->local();
  a.onLocal = jfBase_->onLocal();
  return a;
}

LibraryRepository::Addresses LibraryRepository::seerrAddresses() const {
  Addresses a;
  if (!seerr_) return a;
  auto b = seerr_->base();
  a.main = b->main();
  a.local = b->local();
  a.onLocal = b->onLocal();
  return a;
}

std::string LibraryRepository::serverId() const { return jfKeeper_ ? jfKeeper_->expectedId() : std::string(); }

void LibraryRepository::setLocalAddresses(const std::string& jellyfin, const std::string& seerr) {
  if (jfKeeper_) {
    opts_.session.localUrl = jellyfin;
    jfKeeper_->setAddresses(jfBase_->main(), jellyfin);
    if (!jellyfin.empty() && opts_.networkAllowed) jfKeeper_->start();
  }
  if (seerr_ && seerrKeeper_) {
    opts_.seerr.localUrl = seerr;
    seerrKeeper_->setAddresses(seerr_->base()->main(), seerr);
    if (!seerr.empty() && opts_.networkAllowed) seerrKeeper_->start();
  }
}

bool LibraryRepository::canRequest() const {
  return seerr_ && !seerr_->signedOut() && online_ && opts_.networkAllowed && !offline_;
}

void LibraryRepository::discover(Callback<std::vector<Row>> cb) {
  if (!canRequest()) return fail(cb, "Seerr not available");
  seerr_->discover(guard<std::vector<Row>>(cb));
}

void LibraryRepository::requests(Callback<std::vector<Item>> cb) {
  if (!canRequest()) return fail(cb, "Seerr not available");
  seerr_->requests(guard<std::vector<Item>>(cb));
}

void LibraryRepository::requestAccess(Callback<RequestAccess> cb) {
  if (!canRequest()) return fail(cb, "Seerr not available");
  seerr_->access(guard<RequestAccess>(cb));
}

void LibraryRepository::requestView(const Item& item, Callback<Item> cb) {
  if (!canRequest() || item.tmdbId.empty() || (item.kind != ItemKind::Movie && item.kind != ItemKind::Series))
    return fail(cb, "Seerr not available");
  seerr_->item(item.kind, item.tmdbId, guard<Item>(cb));
}

void LibraryRepository::request(const Item& item, const std::vector<int>& seasons, Callback<RequestOutcome> cb) {
  if (!canRequest() || item.tmdbId.empty()) {
    Result<RequestOutcome> r;
    r.ok = true;
    r.value.kind = RequestOutcome::Kind::Failed;
    r.value.message = "Seerr not available";
    std::weak_ptr<bool> alive = alive_;
    main_->post([alive, cb, r] {
      if (auto a = alive.lock(); a && *a) cb(r);
    });
    return;
  }
  seerr_->request(item, seasons, guard<RequestOutcome>(cb));
}

}  // namespace mt::media
