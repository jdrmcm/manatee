#include "media/seerr.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <thread>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "media/jellyfin_api.h"
#include "media/jellyfin_repository.h"
#include "media/seerr_api.h"
#include "media/server_address.h"

namespace mt::media {

using nlohmann::json;

namespace {

constexpr const char* kApi = "/api/v1";

json parseJson(const std::string& s) { return json::parse(s, nullptr, false); }

std::string str(const json& j, const char* k) {
  if (!j.is_object()) return {};
  auto it = j.find(k);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool readFile(const std::string& path, std::string& out) {
  std::ifstream f(path);
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

// "3.5.1" -> 30501.
int versionNumber(const std::string& v) {
  int parts[3] = {0, 0, 0}, i = 0;
  for (char c : v) {
    if (c == '.') {
      if (++i > 2) break;
    } else if (c >= '0' && c <= '9') {
      parts[i] = parts[i] * 10 + (c - '0');
    } else {
      break;
    }
  }
  return parts[0] * 10000 + parts[1] * 100 + parts[2];
}

std::string lowerHex(const std::string& id) {
  std::string out;
  for (char c : id)
    if (c != '-') out += char(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

net::Request anonymous(const std::string& method, const std::string& url) {
  net::Request r;
  r.method = method;
  r.url = url;
  r.headers = {"Accept: application/json"};
  r.connectTimeoutMs = 3000;
  r.timeoutMs = 10000;
  return r;
}

void authHeaders(net::Request& r, const SeerrSession& s) {
  if (!s.apiKey.empty()) {
    r.headers.push_back("X-Api-Key: " + s.apiKey);
    if (s.userId > 0) r.headers.push_back("X-API-User: " + std::to_string(s.userId));
  } else {
    r.headers.push_back("Cookie: " + s.cookie);
  }
}

}  // namespace

// ---------------------------------------------------------------- session file

bool loadSeerrSession(const std::string& path, SeerrSession& out) {
  std::string text;
  if (!readFile(path, text)) return false;
  json j = parseJson(text);
  if (!j.is_object()) return false;
  SeerrSession s;
  s.url = str(j, "url");
  s.cookie = str(j, "cookie");
  s.apiKey = str(j, "apiKey");
  s.userId = j.value("userId", 0);
  s.jellyfinUserId = str(j, "jellyfinUserId");
  s.version = str(j, "version");
  s.imageProxy = j.value("imageProxy", false);
  s.partialRequests = j.value("partialRequests", true);
  s.localUrl = str(j, "localUrl");
  s.fingerprint = str(j, "fingerprint");
  if (!s.valid()) return false;
  out = s;
  return true;
}

bool saveSeerrSession(const std::string& path, const SeerrSession& s) {
  json j = {{"url", s.url},
            {"cookie", s.cookie},
            {"apiKey", s.apiKey},
            {"userId", s.userId},
            {"jellyfinUserId", s.jellyfinUserId},
            {"version", s.version},
            {"imageProxy", s.imageProxy},
            {"partialRequests", s.partialRequests}};
  if (!s.localUrl.empty()) j["localUrl"] = s.localUrl;
  if (!s.fingerprint.empty()) j["fingerprint"] = s.fingerprint;
  return writePrivate(path, j.dump(2) + "\n");
}

bool loadDevSeerr(const std::string& path, SeerrSession& out) {
  std::string text;
  if (!readFile(path, text)) return false;
  json j = parseJson(text);
  if (!j.is_object()) return false;
  SeerrSession s;
  s.url = normalizeServerUrl(str(j, "seerr_url"));
  s.cookie = str(j, "seerr_cookie");
  if (!s.cookie.empty() && s.cookie.find('=') == std::string::npos) s.cookie = "connect.sid=" + s.cookie;
  s.apiKey = str(j, "seerr_api_key");
  s.jellyfinUserId = str(j, "user_id");
  s.localUrl = normalizeServerUrl(str(j, "seerr_local_url"));
  if (!s.valid()) return false;
  out = s;
  return true;
}

std::string devSeerrUrl(const std::string& path) {
  std::string text;
  if (!readFile(path, text)) return {};
  json j = parseJson(text);
  return normalizeServerUrl(str(j, "seerr_url"));
}

// ---------------------------------------------------------------- link steps

SeerrServer probeSeerr(net::Transport& t, const std::string& typed) {
  SeerrServer info;
  std::string base = normalizeServerUrl(typed);
  if (base.empty()) {
    info.error = "Enter the Seerr address";
    return info;
  }
  std::vector<std::string> candidates;
  if (typed.find("://") == std::string::npos) candidates.push_back("https://" + base.substr(base.find("://") + 3));
  candidates.push_back(base);
  for (auto& url : candidates) {
    net::Response res = t.send(anonymous("GET", url + kApi + "/status"));
    json st = parseJson(res.body);
    if (!res.ok() || !st.is_object() || str(st, "version").empty()) {
      info.error = res.error.empty() ? "Not a Seerr server" : "Server not reachable";
      continue;
    }
    info.url = url;
    // Keep the address after redirects (http to https, a path prefix).
    const std::string tail = std::string(kApi) + "/status";
    if (res.effectiveUrl.size() > tail.size() &&
        res.effectiveUrl.compare(res.effectiveUrl.size() - tail.size(), tail.size(), tail) == 0)
      info.url = normalizeServerUrl(res.effectiveUrl.substr(0, res.effectiveUrl.size() - tail.size()));
    info.version = str(st, "version");
    net::Response pr = t.send(anonymous("GET", info.url + kApi + "/settings/public"));
    json pub = parseJson(pr.body);
    if (!pr.ok() || !pub.is_object()) {
      info.error = "Not a Seerr server";
      continue;
    }
    // mediaServerType 2 is Jellyfin. Quick Connect sign-in came in 3.4.0.
    bool jellyfin = pub.value("mediaServerType", 0) == 2;
    if (!jellyfin) {
      info.error = "This Seerr does not use Jellyfin";
      return info;
    }
    info.quickConnect = pub.value("mediaServerLogin", true) && versionNumber(info.version) >= 30400;
    info.partialRequests = pub.value("partialRequestsEnabled", true);
    info.imageProxy = pub.value("cacheImages", false);
    info.fingerprint = seerrFingerprint(pr.body);
    info.ok = true;
    info.error.clear();
    return info;
  }
  return info;
}

std::vector<std::string> guessSeerrUrls(const std::string& jellyfinUrl) {
  std::vector<std::string> out;
  std::string url = normalizeServerUrl(jellyfinUrl);
  size_t sep = url.find("://");
  if (sep == std::string::npos) return out;
  std::string scheme = url.substr(0, sep + 3);
  std::string rest = url.substr(sep + 3);
  std::string hostPort = rest.substr(0, rest.find('/'));
  std::string host = hostPort.substr(0, hostPort.find(':'));
  std::string port = hostPort.find(':') != std::string::npos ? hostPort.substr(hostPort.find(':') + 1) : "";
  auto add = [&](const std::string& u) {
    for (auto& o : out)
      if (o == u) return;
    out.push_back(u);
  };
  // jellyfin.example.com -> seerr.example.com and friends.
  size_t dot = host.find('.');
  std::string first = host.substr(0, dot);
  std::string lower;
  for (char c : first) lower += char(std::tolower(static_cast<unsigned char>(c)));
  if (dot != std::string::npos && (lower == "jellyfin" || lower == "jf" || lower == "media" || lower == "watch")) {
    std::string domain = host.substr(dot);
    for (const char* name : {"seerr", "requests", "jellyseerr", "overseerr", "request"})
      add(scheme + name + domain);
  }
  // Same machine, Seerr's default port.
  bool ip = !host.empty() && (std::isdigit(static_cast<unsigned char>(host[0])) || host == "localhost");
  if (port == "8096" || port == "8920" || ip || dot == std::string::npos) add("http://" + host + ":5055");
  return out;
}

SeerrCode seerrQuickConnectInitiate(net::Transport& t, const std::string& url) {
  SeerrCode out;
  net::Response res = t.send(anonymous("POST", url + kApi + "/auth/jellyfin/quickconnect/initiate"));
  json j = parseJson(res.body);
  if (!res.ok() || !j.is_object()) {
    out.error = res.status == 403 ? "Quick Connect is off on this Seerr"
                : res.error.empty() ? "Seerr could not make a code"
                                    : "Seerr not reachable";
    return out;
  }
  out.code = str(j, "code");
  out.secret = str(j, "secret");
  out.ok = !out.code.empty() && !out.secret.empty();
  if (!out.ok) out.error = "Seerr could not make a code";
  return out;
}

int seerrQuickConnectCheck(net::Transport& t, const std::string& url, const std::string& secret) {
  net::Response res =
      t.send(anonymous("GET", url + kApi + "/auth/jellyfin/quickconnect/check?secret=" + net::urlEncode(secret)));
  if (res.status == 404 || res.status == 400 || res.status == 403) return -1;
  if (!res.ok()) return 0;
  json j = parseJson(res.body);
  return j.is_object() && j.value("authenticated", false) ? 1 : 0;
}

bool seerrQuickConnectFinish(net::Transport& t, const SeerrServer& server, const std::string& secret,
                             SeerrSession& out, std::string& error) {
  net::Request r = anonymous("POST", server.url + kApi + "/auth/jellyfin/quickconnect/authenticate");
  r.headers.push_back("Content-Type: application/json");
  r.body = json{{"secret", secret}}.dump();
  net::Response res = t.send(r);
  json user = parseJson(res.body);
  std::string cookie = seerr::sessionCookie(res.cookies);
  if (!res.ok() || !user.is_object() || cookie.empty()) {
    error = res.status == 403 ? "No Seerr access for this account" : "Seerr sign-in failed";
    LOGW("seerr: sign-in failed (%d %s)", res.status, res.error.c_str());
    return false;
  }
  SeerrSession s;
  s.url = server.url;
  s.fingerprint = server.fingerprint;
  s.cookie = cookie;
  s.userId = user.value("id", 0);
  s.jellyfinUserId = str(user, "jellyfinUserId");
  s.version = server.version;
  s.imageProxy = server.imageProxy;
  s.partialRequests = server.partialRequests;
  out = s;
  return true;
}

bool jellyfinAuthorize(net::Transport& t, const Session& jf, const std::string& code, std::string& error) {
  net::Request r;
  r.method = "POST";
  r.url = jf.serverUrl + "/QuickConnect/Authorize?code=" + net::urlEncode(code);
  r.headers = {jf::authHeader(jf::deviceName(), jf.deviceId, JellyfinRepository::kVersion, jf.accessToken),
               "Accept: application/json"};
  r.timeoutMs = 10000;
  net::Response res = t.send(r);
  if (res.ok()) {
    json j = parseJson(res.body);
    if (!j.is_boolean() || j.get<bool>()) return true;
  }
  error = res.status == 401 || res.status == 403 ? "Jellyfin did not allow approving the code"
          : res.status == 404                    ? "Jellyfin did not know the code"
                                                 : "Jellyfin could not approve the code";
  LOGW("seerr: approving the code on Jellyfin failed (%d %s)", res.status, res.error.c_str());
  return false;
}

bool linkSeerr(net::Transport& t, const SeerrServer& server, const Session& jf, SeerrSession& out,
               std::string& error, SeerrCode* codeOut) {
  SeerrCode code = seerrQuickConnectInitiate(t, server.url);
  if (!code.ok) {
    error = code.error;
    return false;
  }
  if (codeOut) *codeOut = code;
  if (!jellyfinAuthorize(t, jf, code.code, error)) return false;
  // Seerr asks Jellyfin; the approval is there already, so this answers
  // at once. A few tries cover a slow server.
  int state = 0;
  for (int i = 0; i < 6 && state == 0; ++i) {
    state = seerrQuickConnectCheck(t, server.url, code.secret);
    if (state == 0) std::this_thread::sleep_for(std::chrono::milliseconds(400));
  }
  if (state != 1) {
    error = "Seerr did not see the approval";
    return false;
  }
  return seerrQuickConnectFinish(t, server, code.secret, out, error);
}

bool seerrApiKeyLink(net::Transport& t, const SeerrServer& server, const std::string& key,
                     const std::string& jellyfinUserId, SeerrSession& out, std::string& error) {
  std::string k;
  for (char c : key)
    if (!std::isspace(static_cast<unsigned char>(c))) k += c;
  net::Request me = anonymous("GET", server.url + kApi + "/auth/me");
  me.headers.push_back("X-Api-Key: " + k);
  net::Response res = t.send(me);
  if (!res.ok()) {
    error = res.status == 401 || res.status == 403 ? "Seerr did not accept the key" : "Seerr not reachable";
    return false;
  }
  // The key acts as the owner; requests should be the Jellyfin user's own.
  int userId = 0;
  std::string want = lowerHex(jellyfinUserId);
  for (int skip = 0; skip < 2000 && userId == 0; skip += 100) {
    net::Request r = anonymous("GET", server.url + kApi + "/user?take=100&skip=" + std::to_string(skip));
    r.headers.push_back("X-Api-Key: " + k);
    net::Response lr = t.send(r);
    json j = parseJson(lr.body);
    const json* list = j.is_object() && j.contains("results") && j["results"].is_array() ? &j["results"] : nullptr;
    if (!lr.ok() || !list || list->empty()) break;
    for (auto& u : *list)
      if (!want.empty() && lowerHex(str(u, "jellyfinUserId")) == want) userId = u.value("id", 0);
  }
  if (userId == 0) {
    error = "No Seerr user for this Jellyfin account";
    return false;
  }
  SeerrSession s;
  s.url = server.url;
  s.fingerprint = server.fingerprint;
  s.apiKey = k;
  s.userId = userId;
  s.jellyfinUserId = jellyfinUserId;
  s.version = server.version;
  s.imageProxy = server.imageProxy;
  s.partialRequests = server.partialRequests;
  out = s;
  return true;
}

// ---------------------------------------------------------------- repository

SeerrRepository::SeerrRepository(SeerrSession s, CacheStore* store, net::Transport* transport, MainQueue* main,
                                 int threads)
    : s_(std::move(s)), store_(store), transport_(transport), main_(main), pool_(threads, "mt-seerr") {
  base_ = std::make_shared<ServerBase>(s_.url, s_.localUrl);
}

SeerrRepository::~SeerrRepository() {
  *alive_ = false;
  *cancel_ = true;
  pool_.clear();
}

SeerrSession SeerrRepository::session() const {
  SeerrSession s;
  {
    std::lock_guard<std::mutex> lock(mu_);
    s = s_;
  }
  s.url = base_->url();
  return s;
}

net::Response SeerrRepository::send(const std::string& method, const std::string& path, const std::string& body,
                                     int timeoutMs) {
  net::Response res;
  bool movedOn = false;
  for (int attempt = 0; attempt < 2; ++attempt) {
    SeerrSession s = session();
    net::Request r;
    r.method = method;
    r.url = s.url + kApi + path;
    r.headers = {"Accept: application/json"};
    if (!body.empty()) r.headers.push_back("Content-Type: application/json");
    authHeaders(r, s);
    r.body = body;
    r.timeoutMs = timeoutMs;
    r.cancel = cancel_;
    res = transport_->send(r);
    if (res.status == 0 && !res.error.empty() && !*cancel_ && onNetError && !movedOn) {
      // No answer: the keeper may move to the other address; try there once.
      onNetError(s.url);
      if (base_->url() != s.url) {
        movedOn = true;
        --attempt;
        continue;
      }
    }
    if ((res.status != 401 && res.status != 403) || attempt == 1) return res;
    // 403 also means "not allowed" or "over quota". Only a session that
    // /auth/me refuses is gone.
    net::Request me;
    me.url = s.url + std::string(kApi) + "/auth/me";
    me.headers = {"Accept: application/json"};
    authHeaders(me, s);
    me.timeoutMs = 8000;
    me.cancel = cancel_;
    net::Response mr = transport_->send(me);
    if (mr.status != 401 && mr.status != 403) return res;
    LOGW("seerr: the session expired");
    std::lock_guard<std::mutex> lock(relinkMu_);
    if (session().cookie != s.cookie || session().apiKey != s.apiKey) continue;  // another thread relinked
    SeerrSession fresh = s;
    if (s.apiKey.empty() && relink && relink(fresh) && fresh.valid()) {
      LOGI("seerr: linked again");
      fresh.url = base_->main();  // the saved session keeps both addresses
      fresh.localUrl = base_->local();
      {
        std::lock_guard<std::mutex> l(mu_);
        s_ = fresh;
      }
      std::weak_ptr<bool> alive = alive_;
      main_->post([this, alive, fresh] {
        if (auto a = alive.lock(); a && *a && onSession) onSession(&fresh);
      });
      continue;
    }
    signedOut_ = true;
    std::weak_ptr<bool> alive = alive_;
    main_->post([this, alive] {
      if (auto a = alive.lock(); a && *a && onSession) onSession(nullptr);
    });
    return res;
  }
  return res;
}

template <class T>
void SeerrRepository::deliver(const Callback<T>& cb, Result<T> r) {
  std::weak_ptr<bool> alive = alive_;
  main_->post([alive, cb, r = std::move(r)] {
    if (auto a = alive.lock(); a && *a) cb(r);
  });
}

template <class T>
void SeerrRepository::cachedGet(const std::string& key, std::function<bool(T&)> fetch,
                                std::function<void(T&)> markStale, Callback<T> cb) {
  pool_.post([this, key, fetch, markStale, cb] {
    T cached;
    bool hadCache = false;
    std::string s;
    if (store_ && store_->get(key, s) && deserialize(s, cached)) {
      hadCache = true;
      deliver<T>(cb, {cached, true, true, false, {}});
    }
    T v;
    if (fetch(v)) {
      if (store_) store_->put(key, serialize(v));
      deliver<T>(cb, {std::move(v), true, false, true, {}});
    } else if (hadCache) {
      // The service did not answer: the stored answer again, marked stale.
      markStale(cached);
      deliver<T>(cb, {std::move(cached), true, true, true, {}});
    } else {
      deliver<T>(cb, {T{}, false, false, true, "Seerr not reachable"});
    }
  });
}

namespace {
void staleItems(std::vector<Item>& v) {
  for (auto& it : v) it.request.stale = true;
}
}  // namespace

void SeerrRepository::discover(Callback<std::vector<Row>> cb) {
  struct Def {
    const char *id, *title, *path;
  };
  static const Def defs[] = {{"seerr-trending", "Trending", "/discover/trending?page=1"},
                             {"seerr-movies", "Popular Movies", "/discover/movies?page=1"},
                             {"seerr-tv", "Popular Shows", "/discover/tv?page=1"},
                             {"seerr-upcoming", "Upcoming", "/discover/movies/upcoming?page=1"}};
  pool_.post([this, cb] {
    const std::string key = "seerr/discover";
    bool hadCache = false;
    std::vector<Row> cached;
    std::string s;
    if (store_ && store_->get(key, s) && deserialize(s, cached)) {
      hadCache = true;
      deliver<std::vector<Row>>(cb, {cached, true, true, false, {}});
    }
    // The four lists in parallel; the last one in assembles.
    struct Shared {
      std::mutex mu;
      int left = 4;
      std::vector<std::vector<Item>> lists{4};
      bool anyOk = false;
    };
    auto sh = std::make_shared<Shared>();
    for (int i = 0; i < 4; ++i) {
      pool_.post([this, cb, sh, i, key, hadCache, cached] {
        net::Response r = send("GET", defs[i].path);
        std::vector<Item> items;
        bool ok = false;
        if (r.ok()) {
          json j = parseJson(r.body);
          ok = j.is_object();
          items = seerr::parseResults(j);
          if (items.size() > 20) items.resize(20);
        }
        bool last;
        {
          std::lock_guard<std::mutex> lock(sh->mu);
          sh->lists[i] = std::move(items);
          sh->anyOk |= ok;
          last = --sh->left == 0;
        }
        if (!last) return;
        if (!sh->anyOk) {
          if (hadCache) {
            std::vector<Row> rows = cached;
            for (auto& row : rows) staleItems(row.items);
            deliver<std::vector<Row>>(cb, {std::move(rows), true, true, true, {}});
          } else {
            deliver<std::vector<Row>>(cb, {{}, false, false, true, "Seerr not reachable"});
          }
          return;
        }
        std::vector<Row> rows;
        for (int k = 0; k < 4; ++k)
          if (!sh->lists[k].empty()) rows.push_back({defs[k].id, defs[k].title, RowKind::Discover, {}, sh->lists[k]});
        if (store_) store_->put(key, serialize(rows));
        deliver<std::vector<Row>>(cb, {std::move(rows), true, false, true, {}});
      });
    }
  });
}

void SeerrRepository::search(const std::string& text, Callback<std::vector<Item>> cb) {
  std::string path = "/search?query=" + net::urlEncode(text) + "&page=1";
  pool_.post([this, path, cb] {
    net::Response r = send("GET", path);
    json j = parseJson(r.body);
    if (!r.ok() || !j.is_object()) {
      deliver<std::vector<Item>>(cb, {{}, false, false, true, "Seerr not reachable"});
      return;
    }
    deliver<std::vector<Item>>(cb, {seerr::parseResults(j), true, false, true, {}});
  });
}

bool SeerrRepository::fetchItem(ItemKind kind, const std::string& tmdbId, Item& out, std::string* rawTv) {
  bool tv = kind == ItemKind::Series;
  net::Response r = send("GET", std::string(tv ? "/tv/" : "/movie/") + tmdbId);
  if (!r.ok()) return false;
  json j = parseJson(r.body);
  if (!j.is_object()) return false;
  out = tv ? seerr::parseTv(j) : seerr::parseMovie(j);
  if (rawTv) *rawTv = r.body;
  if (out.tmdbId.empty()) return false;
  if (store_) store_->put(std::string("seerr/") + (tv ? "tv/" : "movie/") + tmdbId, serialize(out));
  return true;
}

void SeerrRepository::item(ItemKind kind, const std::string& tmdbId, Callback<Item> cb) {
  std::string key = std::string("seerr/") + (kind == ItemKind::Series ? "tv/" : "movie/") + tmdbId;
  cachedGet<Item>(
      key, [this, kind, tmdbId](Item& out) { return fetchItem(kind, tmdbId, out); },
      [](Item& it) { it.request.stale = true; }, cb);
}

void SeerrRepository::seasons(const std::string& tmdbId, Callback<std::vector<Item>> cb) {
  cachedGet<std::vector<Item>>(
      "seerr/seasons/" + tmdbId,
      [this, tmdbId](std::vector<Item>& out) {
        Item show;
        std::string raw;
        if (!fetchItem(ItemKind::Series, tmdbId, show, &raw)) return false;
        out = seerr::parseSeasonItems(parseJson(raw));
        return true;
      },
      staleItems, cb);
}

void SeerrRepository::episodes(const std::string& tmdbId, int season, Callback<std::vector<Item>> cb) {
  std::string path = "/tv/" + tmdbId + "/season/" + std::to_string(season);
  cachedGet<std::vector<Item>>(
      "seerr/episodes/" + tmdbId + "/" + std::to_string(season),
      [this, path, tmdbId](std::vector<Item>& out) {
        net::Response r = send("GET", path);
        json j = parseJson(r.body);
        if (!r.ok() || !j.is_object()) return false;
        out = seerr::parseEpisodes(j, tmdbId);
        return true;
      },
      [](std::vector<Item>&) {}, cb);
}

void SeerrRepository::ratings(ItemKind kind, const std::string& tmdbId, Callback<Ratings> cb) {
  bool tv = kind == ItemKind::Series;
  std::string path = tv ? "/tv/" + tmdbId + "/ratings" : "/movie/" + tmdbId + "/ratingscombined";
  cachedGet<Ratings>(
      std::string("seerr/ratings/") + (tv ? "tv/" : "movie/") + tmdbId,
      [this, path, tv](Ratings& out) {
        net::Response r = send("GET", path);
        // No ratings known answers 404: an answer all the same.
        if (r.status == 404) {
          out = {};
          return true;
        }
        json j = parseJson(r.body);
        if (!r.ok() || !j.is_object()) return false;
        out = tv ? seerr::parseTvRatings(j) : seerr::parseMovieRatings(j);
        return true;
      },
      [](Ratings&) {}, cb);
}

void SeerrRepository::recommended(ItemKind kind, const std::string& tmdbId, Callback<std::vector<Item>> cb) {
  bool tv = kind == ItemKind::Series;
  std::string path = std::string(tv ? "/tv/" : "/movie/") + tmdbId + "/recommendations?page=1";
  cachedGet<std::vector<Item>>(
      std::string("seerr/recommended/") + (tv ? "tv/" : "movie/") + tmdbId,
      [this, path](std::vector<Item>& out) {
        net::Response r = send("GET", path);
        json j = parseJson(r.body);
        if (!r.ok() || !j.is_object()) return false;
        out = seerr::parseResults(j);
        if (out.size() > 20) out.resize(20);
        return true;
      },
      staleItems, cb);
}

void SeerrRepository::person(const std::string& tmdbId, Callback<Item> cb) {
  cachedGet<Item>(
      "seerr/person/" + tmdbId,
      [this, tmdbId](Item& out) {
        net::Response r = send("GET", "/person/" + tmdbId);
        json j = parseJson(r.body);
        if (!r.ok() || !j.is_object()) return false;
        out = seerr::parsePerson(j);
        return !out.tmdbId.empty();
      },
      [](Item&) {}, cb);
}

void SeerrRepository::credits(const std::string& tmdbId, Callback<std::vector<Item>> cb) {
  cachedGet<std::vector<Item>>(
      "seerr/credits/" + tmdbId,
      [this, tmdbId](std::vector<Item>& out) {
        net::Response r = send("GET", "/person/" + tmdbId + "/combined_credits");
        json j = parseJson(r.body);
        if (!r.ok() || !j.is_object()) return false;
        out = seerr::parseCredits(j);
        if (out.size() > 60) out.resize(60);
        return true;
      },
      staleItems, cb);
}

void SeerrRepository::requests(Callback<std::vector<Item>> cb) {
  cachedGet<std::vector<Item>>(
      "seerr/requests",
      [this](std::vector<Item>& out) {
        int uid = session().userId;
        std::string path = "/request?take=40&skip=0&sort=added&filter=all";
        if (uid > 0) path += "&requestedBy=" + std::to_string(uid);
        net::Response r = send("GET", path);
        json j = parseJson(r.body);
        if (!r.ok() || !j.is_object()) return false;
        std::vector<Item> list = seerr::parseRequests(j);
        // The list has ids only: titles and artwork come from the details,
        // from the store when known, fetched in parallel when not.
        struct Shared {
          std::mutex mu;
          std::condition_variable cv;
          int running = 0;
          bool closed = false;
        };
        auto sh = std::make_shared<Shared>();
        std::vector<Item> details(list.size());
        std::vector<int> missing;
        for (size_t i = 0; i < list.size(); ++i) {
          std::string s;
          std::string key = std::string("seerr/") + (list[i].kind == ItemKind::Series ? "tv/" : "movie/") +
                            list[i].tmdbId;
          if (!(store_ && store_->get(key, s) && deserialize(s, details[i]))) missing.push_back(int(i));
        }
        // Fetch on this thread and up to three helpers. A helper that has
        // not started by the time this thread is done does nothing, so no
        // thread waits on a job that cannot run.
        std::atomic<size_t> next{0};
        auto work = [this, &list, &details, &missing, &next] {
          for (size_t k; (k = next++) < missing.size();) {
            int i = missing[k];
            fetchItem(list[i].kind, list[i].tmdbId, details[i]);
          }
        };
        int helpers = std::min<int>(3, int(missing.size()) - 1);
        for (int h = 0; h < helpers; ++h)
          pool_.post([sh, work] {
            {
              std::lock_guard<std::mutex> lock(sh->mu);
              if (sh->closed) return;
              ++sh->running;
            }
            work();
            std::lock_guard<std::mutex> lock(sh->mu);
            --sh->running;
            sh->cv.notify_all();
          }, true);
        work();
        {
          std::unique_lock<std::mutex> lock(sh->mu);
          sh->closed = true;
          sh->cv.wait(lock, [&] { return sh->running == 0; });
        }
        out.clear();
        for (size_t i = 0; i < list.size(); ++i) {
          Item it = details[i].id.empty() ? list[i] : details[i];
          it.request.status = list[i].request.status;
          it.request.progress = list[i].request.progress;
          it.request.requested = list[i].request.requested;
          if (!list[i].request.libraryId.empty()) it.request.libraryId = list[i].request.libraryId;
          out.push_back(std::move(it));
        }
        return true;
      },
      staleItems, cb);
}

void SeerrRepository::access(Callback<RequestAccess> cb) {
  pool_.post([this, cb] {
    net::Response r = send("GET", "/auth/me");
    json user = parseJson(r.body);
    if (!r.ok() || !user.is_object()) {
      deliver<RequestAccess>(cb, {RequestAccess{}, false, false, true, "Seerr not reachable"});
      return;
    }
    int id = user.value("id", 0);
    if (id > 0 && session().userId == 0) {
      std::lock_guard<std::mutex> lock(mu_);
      if (s_.apiKey.empty()) s_.userId = id;
    }
    int uid = session().userId > 0 ? session().userId : id;
    net::Response q = send("GET", "/user/" + std::to_string(uid) + "/quota");
    json quota = parseJson(q.body);
    if (!q.ok()) quota = json::object();
    // With a key, /auth/me is the key's owner; the user's own permissions
    // come from their record.
    if (!session().apiKey.empty() && uid != id) {
      net::Response u = send("GET", "/user/" + std::to_string(uid));
      json other = parseJson(u.body);
      if (u.ok() && other.is_object()) user = other;
    }
    RequestAccess a = seerr::parseAccess(user, quota);
    a.partialRequests = session().partialRequests;
    deliver<RequestAccess>(cb, {a, true, false, true, {}});
  });
}

void SeerrRepository::request(const Item& item, const std::vector<int>& seasons, Callback<RequestOutcome> cb) {
  bool tv = item.kind == ItemKind::Series;
  json body = {{"mediaType", tv ? "tv" : "movie"}, {"mediaId", std::strtoll(item.tmdbId.c_str(), nullptr, 10)}};
  if (tv) {
    if (long long tvdb = std::strtoll(item.tvdbId.c_str(), nullptr, 10); tvdb > 0) body["tvdbId"] = tvdb;
    if (seasons.empty())
      body["seasons"] = "all";
    else
      body["seasons"] = seasons;
  }
  std::string text = body.dump();
  ItemKind kind = item.kind;
  std::string tmdbId = item.tmdbId;
  pool_.post([this, text, kind, tmdbId, cb] {
    net::Response r = send("POST", "/request", text, 15000);
    RequestOutcome o;
    if (r.status == 0) {
      o.kind = RequestOutcome::Kind::Failed;
      o.message = "Seerr not reachable";
    } else {
      o = seerr::parseRequestAnswer(r.status, r.body);
    }
    LOGI("SEERR request %s %s: %d (%s)", kind == ItemKind::Series ? "tv" : "movie", tmdbId.c_str(), r.status,
         o.message.c_str());
    if (o.kind == RequestOutcome::Kind::Ok || o.kind == RequestOutcome::Kind::Exists) {
      ++version_;
      // The title's own state now, with every season.
      Item fresh;
      if (fetchItem(kind, tmdbId, fresh)) {
        RequestStatus answered = o.info.status;
        o.info = fresh.request;
        if (o.info.status == RequestStatus::None) o.info.status = answered;
      }
      if (store_) store_->erase("seerr/requests");
    }
    deliver<RequestOutcome>(cb, {o, true, false, true, {}});
  });
}

ImageRequest SeerrRepository::image(const ImageRef& ref, int width) const {
  ImageRequest r;
  if (ref.tag.empty() || ref.tag[0] != '/') return r;
  std::string size = seerr::tmdbSize(ref.kind, width);
  r.key = "tmdb/" + size + ref.tag;
  SeerrSession s = session();
  // Seerr's image cache serves TMDB paths under /imageproxy/tmdb.
  r.url = (s.imageProxy ? s.url + "/imageproxy/tmdb" : std::string("https://image.tmdb.org")) + "/t/p/" + size +
          ref.tag;
  return r;
}

}  // namespace mt::media
