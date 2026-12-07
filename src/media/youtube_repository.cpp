#include "media/youtube_repository.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "core/log.h"
#include "media/media_url.h"

namespace mt::media {

namespace {

constexpr int kUnreachableMs = 20000;  // after a failed request, offline this long
constexpr size_t kRecentMax = 60, kChannelsMax = 30;
const char* kRecentKey = "yt/recent";
const char* kChannelsKey = "yt/channels";
const char* kVisitorKey = "yt/visitor";
const char* kCommentsFile = "comments.json";  // in a download's folder, with comments/<n>.img
constexpr size_t kSavedComments = 20;
constexpr int64_t kFeedFreshS = 300;  // the tab asks for a signed-in feed again after this
constexpr size_t kFeedRow = 20;       // cards in a feed's row on the tab

int64_t steadyMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Words of a search, lower case.
std::vector<std::string> words(const std::string& q) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : lower(q)) {
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!cur.empty()) out.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

// A channel item made from what a video knows about its channel.
Item channelOf(const Item& v) {
  Item ch;
  ch.kind = ItemKind::Channel;
  ch.name = v.channel;
  ch.channel = v.channel;
  ch.channelId = v.channelId;
  ch.id = v.channelId.empty() ? std::string() : youtubeChannelItemId(v.channelId);
  ch.primary = v.channelThumb;
  ch.primaryAspect = 1;
  return ch;
}

bool readText(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

bool writeAtomic(const std::string& path, const std::string& bytes) {
  std::string tmp = path + ".tmp";
  int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) return false;
  size_t off = 0;
  while (off < bytes.size()) {
    ssize_t n = ::write(fd, bytes.data() + off, bytes.size() - off);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      ::close(fd);
      ::unlink(tmp.c_str());
      return false;
    }
    off += size_t(n);
  }
  ::fdatasync(fd);
  ::close(fd);
  return ::rename(tmp.c_str(), path.c_str()) == 0;
}

}  // namespace

YoutubeRepository::YoutubeRepository(CacheStore* store, net::Transport* transport, MainQueue* main,
                                     bool networkAllowed, Hooks hooks)
    : store_(store), transport_(transport), main_(main), networkAllowed_(networkAllowed), hooks_(std::move(hooks)) {
  if (store_) store_->get(kVisitorKey, visitor_);
}

YoutubeRepository::~YoutubeRepository() {
  *alive_ = false;
  *cancel_ = true;
  pool_.clear();
}

bool YoutubeRepository::online() {
  int64_t now = steadyMs();
  if (now - routeCheckedAt_ > 5000) {
    routeCheckedAt_ = now;
    route_ = !hooks_.route || hooks_.route();
  }
  bool on = networkAllowed_ && route_ && !(hooks_.offlineByChoice && hooks_.offlineByChoice()) &&
            now >= unreachableUntil_;
  if (!lastOnlineKnown_ || on != lastOnline_) {
    if (lastOnlineKnown_) LOGI("youtube: %s", on ? "online" : "offline");
    lastOnlineKnown_ = true;
    lastOnline_ = on;
    ++version_;
  }
  return on;
}

YoutubeRepository::Fetch YoutubeRepository::post(const std::string& endpoint, const std::string& body,
                                                 std::string& out, std::string& error) {
  std::string visitor;
  {
    std::lock_guard<std::mutex> lock(mu_);
    visitor = visitor_;
  }
  net::Request r;
  r.method = "POST";
  r.url = innertube::endpointUrl(endpoint);
  r.headers = innertube::headers(visitor);
  r.body = body;
  r.connectTimeoutMs = 4000;
  r.timeoutMs = 15000;
  r.cancel = cancel_;
  net::Response res = transport_->send(r);
  if (res.status == 0) {
    error = "Can't reach YouTube";
    LOGW("youtube: %s failed (%s)", endpoint.c_str(), res.error.c_str());
    unreachableUntil_ = steadyMs() + kUnreachableMs;
    return Fetch::Unreachable;
  }
  unreachableUntil_ = 0;
  if (!res.ok()) {
    error = res.status == 429 ? "YouTube limits requests; try again later" : "YouTube did not answer";
    LOGW("youtube: %s answered %d", endpoint.c_str(), res.status);
    return Fetch::Failed;
  }
  out = std::move(res.body);
  if (visitor.empty()) {
    std::string v = innertube::visitorData(out);
    if (!v.empty()) {
      std::lock_guard<std::mutex> lock(mu_);
      visitor_ = v;
      if (store_) store_->put(kVisitorKey, v);
    }
  }
  return Fetch::Ok;
}

template <class T>
void YoutubeRepository::deliver(const Callback<T>& cb, Result<T> r) {
  std::weak_ptr<bool> alive = alive_;
  main_->post([alive, cb, r = std::move(r)] {
    if (auto a = alive.lock(); a && *a) cb(r);
  });
}

void YoutubeRepository::overlay(Item& it) const {
  if (hooks_.overlay && it.kind == ItemKind::Video) hooks_.overlay(it);
}

void YoutubeRepository::overlay(std::vector<Item>& items) const {
  for (Item& it : items) overlay(it);
}

void YoutubeRepository::apply(std::vector<Item>& items) const { overlay(items); }

// Store first (cached, not final), then InnerTube (final). A failed fetch
// after a stored answer comes back with `ok` clear and `cached` set.
template <class T>
void YoutubeRepository::cachedThenFetch(const std::string& key, Callback<T> cb,
                                        std::function<bool(T&, std::string&)> fetch) {
  std::weak_ptr<bool> alive = alive_;
  pool_.post([this, alive, key, cb, fetch] {
    bool had = false;
    std::string stored;
    if (store_ && store_->get(key, stored)) {
      Result<T> r;
      if (deserialize(stored, r.value)) {
        had = true;
        r.ok = true;
        r.cached = true;
        r.final = false;
        deliver(cb, std::move(r));
      }
    }
    Result<T> r;
    r.ok = fetch(r.value, r.error);
    r.cached = had;
    if (r.ok && store_) store_->put(key, serialize(r.value));
    deliver(cb, std::move(r));
  });
}

std::vector<DownloadEntry> YoutubeRepository::downloaded() const {
  std::vector<DownloadEntry> out;
  if (!hooks_.downloads) return out;
  for (auto& e : hooks_.downloads())
    if (isYoutubeId(e.item.id) && e.state == DownloadState::Done) out.push_back(e);
  std::sort(out.begin(), out.end(), [](const DownloadEntry& a, const DownloadEntry& b) { return a.added > b.added; });
  for (auto& e : out) overlay(e.item);
  return out;
}

bool YoutubeRepository::used() const {
  return !loadList(kRecentKey).empty() || !loadList(kChannelsKey).empty() || !downloaded().empty();
}

std::vector<Item> YoutubeRepository::loadList(const std::string& key) const {
  std::vector<Item> v;
  std::string s;
  if (store_ && store_->get(key, s)) deserialize(s, v);
  return v;
}

void YoutubeRepository::pushList(const std::string& key, const Item& it, size_t cap) {
  std::vector<Item> v = loadList(key);
  v.erase(std::remove_if(v.begin(), v.end(), [&](const Item& x) { return x.id == it.id; }), v.end());
  v.insert(v.begin(), it);
  if (v.size() > cap) v.resize(cap);
  if (store_) store_->put(key, serialize(v));
  ++version_;
}

void YoutubeRepository::remember(const Item& video) {
  if (!isYoutubeId(video.id)) return;
  Item it = video;
  it.user = {};
  it.sources.clear();
  it.overview.clear();  // long, and the page fetches it again
  pool_.post([this, it] { pushList(kRecentKey, it, kRecentMax); });
}

void YoutubeRepository::rememberChannel(const Item& channel) {
  if (!isYoutubeChannelId(channel.id) || channel.name.empty()) return;
  Item it = channel;
  it.overview.clear();
  it.backdrop = {};
  pool_.post([this, it] { pushList(kChannelsKey, it, kChannelsMax); });
}

void YoutubeRepository::home(Callback<std::vector<Row>> cb) {
  bool on = online();
  bool account = on && signedIn();
  std::weak_ptr<bool> alive = alive_;
  pool_.post([this, alive, cb, on, account] {
    std::vector<DownloadEntry> dl = downloaded();
    std::vector<Item> downloads;
    for (auto& e : dl) downloads.push_back(e.item);
    auto build = [&](std::vector<YtFeedKind>* stale) {
      Result<std::vector<Row>> r;
      r.ok = true;
      auto row = [&](const std::string& id, const std::string& title, std::vector<Item> items) {
        if (items.empty()) return;
        Row row;
        row.id = id;
        row.title = title;
        row.kind = RowKind::RecentlyAdded;
        row.items = std::move(items);
        r.value.push_back(std::move(row));
      };
      std::vector<Item> going;
      if (on) {
        std::vector<Item> recent = loadList(kRecentKey);
        overlay(recent);
        for (auto& it : recent)
          if (it.user.inProgress()) going.push_back(it);
        row("continue", "Continue watching", going);
        std::vector<Item> subscribed;
        if (account) accountRows(r.value, subscribed, stale);
        row("downloaded", "Downloaded", downloads);
        if (recent.size() > 30) recent.resize(30);
        row("watched", "Watched", recent);
        // Subscriptions first, then channels opened here.
        std::vector<Item> channels = subscribed;
        for (auto& c : loadList(kChannelsKey)) {
          bool have = false;
          for (auto& s : channels) have |= s.id == c.id;
          if (!have) channels.push_back(c);
        }
        row("channels", "Channels", channels);
      } else {
        for (auto& it : downloads)
          if (it.user.inProgress()) going.push_back(it);
        row("continue", "Continue watching", going);
        row("added", "Recently added", downloads);
        // A row per channel, the channel with the newest download first.
        std::vector<std::string> order;
        std::map<std::string, std::vector<Item>> by;
        for (auto& it : downloads) {
          std::string key = it.channel.empty() ? std::string("?") : it.channel;
          if (!by.count(key)) order.push_back(key);
          by[key].push_back(it);
        }
        for (auto& key : order) row("ch:" + key, key == "?" ? "Other" : key, by[key]);
      }
      return r;
    };
    std::vector<YtFeedKind> stale;
    deliver(cb, build(&stale));
    if (stale.empty()) return;
    // Fresh feeds, then the rows again.
    bool any = false;
    for (YtFeedKind k : stale) {
      if (*cancel_) return;
      std::string error;
      if (k == YtFeedKind::Subscriptions) {
        YtSubscriptions subs;
        if (fetchSubscriptions(subs, error) && store_ && !accountKey("subscriptions").empty()) {
          store_->put(accountKey("subscriptions"), serialize(subs));
          any = true;
        }
      } else {
        YtFeed f;
        std::string key = accountKey(std::string("feed/") + feedName(k));
        if (fetchFeed(k, f, error) && store_ && !key.empty()) {
          store_->put(key, serialize(f));
          any = true;
        }
      }
      if (!error.empty()) LOGW("youtube: %s feed: %s", feedName(k), error.c_str());
      if (!signedIn() || steadyMs() < unreachableUntil_) break;
    }
    if (any) deliver(cb, build(nullptr));
  });
}

const char* feedName(YtFeedKind k) {
  switch (k) {
    case YtFeedKind::Home: return "home";
    case YtFeedKind::Subscriptions: return "subscriptions";
    case YtFeedKind::WatchLater: return "wl";
    case YtFeedKind::Playlists: return "playlists";
    case YtFeedKind::History: return "history";
  }
  return "home";
}

const char* feedTitle(YtFeedKind k) {
  switch (k) {
    case YtFeedKind::Home: return "Home";
    case YtFeedKind::Subscriptions: return "Subscriptions";
    case YtFeedKind::WatchLater: return "Watch Later";
    case YtFeedKind::Playlists: return "Playlists";
    case YtFeedKind::History: return "History";
  }
  return "";
}

bool feedFromName(const std::string& name, YtFeedKind& out) {
  for (YtFeedKind k : {YtFeedKind::Home, YtFeedKind::Subscriptions, YtFeedKind::WatchLater, YtFeedKind::Playlists,
                       YtFeedKind::History})
    if (name == feedName(k)) {
      out = k;
      return true;
    }
  return false;
}

bool YoutubeRepository::signedIn() const { return hooks_.auth && hooks_.auth->signedIn(); }

std::string YoutubeRepository::accountKey(const std::string& what) const {
  std::string k = hooks_.auth ? hooks_.auth->storeKey() : std::string();
  return k.empty() ? std::string() : "yt/acct/" + k + "/" + what;
}

void YoutubeRepository::accountRows(std::vector<Row>& rows, std::vector<Item>& channels,
                                    std::vector<YtFeedKind>* stale) {
  if (!store_) return;
  int64_t now = int64_t(std::time(nullptr));
  auto fresh = [&](const std::string& key, std::string& value) {
    int64_t at = 0;
    bool have = store_->get(key, value, &at);
    if (stale && (!have || now - at > kFeedFreshS)) return have ? 1 : -1;  // stale, or missing
    return have ? 0 : -1;
  };
  for (YtFeedKind k : {YtFeedKind::Home, YtFeedKind::Subscriptions, YtFeedKind::WatchLater, YtFeedKind::Playlists,
                       YtFeedKind::History}) {
    std::string value;
    std::vector<Item> items;
    int state;
    if (k == YtFeedKind::Subscriptions) {
      state = fresh(accountKey("subscriptions"), value);
      YtSubscriptions subs;
      if (state >= 0 && deserialize(value, subs)) {
        items = subs.videos.items;
        channels = subs.channels;
      }
    } else {
      state = fresh(accountKey(std::string("feed/") + feedName(k)), value);
      YtFeed f;
      if (state >= 0 && deserialize(value, f)) items = f.items;
    }
    if (stale && state != 0) stale->push_back(k);
    if (items.size() > kFeedRow) items.resize(kFeedRow);
    overlay(items);
    if (items.empty()) continue;
    Row row;
    row.id = std::string("feed:") + feedName(k);
    row.title = feedTitle(k);
    row.kind = RowKind::RecentlyAdded;
    row.libraryId = feedName(k);
    row.items = std::move(items);
    rows.push_back(std::move(row));
  }
}

YoutubeRepository::Fetch YoutubeRepository::tvPost(const std::string& endpoint, const std::string& body,
                                                   std::string& out, std::string& error) {
  YoutubeAuth* auth = hooks_.auth;
  if (!auth) {
    error = "Not signed in to YouTube";
    return Fetch::Failed;
  }
  for (int attempt = 0; attempt < 2; ++attempt) {
    std::string token;
    YoutubeAuth::Token t = auth->accessToken(token, error);
    if (t == YoutubeAuth::Token::Unreachable) {
      unreachableUntil_ = steadyMs() + kUnreachableMs;
      return Fetch::Unreachable;
    }
    if (t == YoutubeAuth::Token::Revoked) forgetAccount();
    if (t != YoutubeAuth::Token::Ok) return Fetch::Failed;
    net::Request r;
    r.method = "POST";
    r.url = innertube::endpointUrl(endpoint);
    r.headers = innertube::tvHeaders(token);
    r.body = body;
    r.connectTimeoutMs = 4000;
    r.timeoutMs = 15000;
    r.cancel = cancel_;
    net::Response res = transport_->send(r);
    if (res.status == 0) {
      error = "Can't reach YouTube";
      LOGW("youtube: TV %s failed (%s)", endpoint.c_str(), res.error.c_str());
      unreachableUntil_ = steadyMs() + kUnreachableMs;
      return Fetch::Unreachable;
    }
    unreachableUntil_ = 0;
    if (res.status == 401 || res.status == 403) {
      LOGW("youtube: TV %s answered %d, refreshing the token", endpoint.c_str(), res.status);
      auth->refused(token);
      continue;
    }
    if (!res.ok()) {
      error = res.status == 429 ? "YouTube limits requests; try again later" : "YouTube did not answer";
      LOGW("youtube: TV %s answered %d", endpoint.c_str(), res.status);
      return Fetch::Failed;
    }
    out = std::move(res.body);
    return Fetch::Ok;
  }
  error = "YouTube refused the account";
  return Fetch::Failed;
}

bool YoutubeRepository::fetchFeed(YtFeedKind kind, YtFeed& out, std::string& error) {
  const char* id = kind == YtFeedKind::Home         ? innertube::kTvHome
                   : kind == YtFeedKind::WatchLater ? innertube::kTvWatchLater
                   : kind == YtFeedKind::Playlists  ? innertube::kTvPlaylists
                   : kind == YtFeedKind::History    ? innertube::kTvHistory
                                                    : innertube::kTvSubscriptions;
  std::string body;
  if (tvPost("browse", innertube::tvBrowseBody(id), body, error) != Fetch::Ok) return false;
  if (kind == YtFeedKind::Subscriptions) {
    YtSubscriptions subs;
    if (!innertube::parseTvSubscriptions(body, subs)) {
      error = "YouTube sent an answer the app can't read";
      return false;
    }
    out = subs.videos;
  } else if (!innertube::parseTvFeed(body, out)) {
    error = "YouTube sent an answer the app can't read";
    return false;
  }
  // Playlists holds playlists; the others videos.
  bool lists = kind == YtFeedKind::Playlists;
  out.items.erase(std::remove_if(out.items.begin(), out.items.end(),
                                 [&](const Item& it) {
                                   return lists ? it.kind != ItemKind::Playlist : it.kind != ItemKind::Video;
                                 }),
                  out.items.end());
  LOGI("youtube: %s, %zu items", feedName(kind), out.items.size());
  return true;
}

bool YoutubeRepository::fetchSubscriptions(YtSubscriptions& out, std::string& error) {
  std::string body;
  if (tvPost("browse", innertube::tvBrowseBody(innertube::kTvSubscriptions), body, error) != Fetch::Ok) return false;
  if (!innertube::parseTvSubscriptions(body, out)) {
    error = "YouTube sent an answer the app can't read";
    return false;
  }
  auto& v = out.videos.items;
  v.erase(std::remove_if(v.begin(), v.end(), [](const Item& it) { return it.kind != ItemKind::Video; }), v.end());
  LOGI("youtube: subscriptions, %zu videos, %zu channels", v.size(), out.channels.size());
  return true;
}

void YoutubeRepository::feed(YtFeedKind kind, Callback<YtFeed> cb) {
  std::string key = accountKey(std::string("feed/") + feedName(kind));
  if (!online() || key.empty()) {
    Result<YtFeed> r;
    r.error = key.empty() ? "Not signed in to YouTube" : "Offline";
    deliver(cb, std::move(r));
    return;
  }
  if (kind == YtFeedKind::Subscriptions) {
    subscriptions([cb](const Result<YtSubscriptions>& r0) {
      Result<YtFeed> r;
      r.ok = r0.ok;
      r.cached = r0.cached;
      r.final = r0.final;
      r.error = r0.error;
      r.value = r0.value.videos;
      cb(r);
    });
    return;
  }
  auto fetch = [this, kind](YtFeed& out, std::string& error) { return fetchFeed(kind, out, error); };
  cachedThenFetch<YtFeed>(key, [this, cb](const Result<YtFeed>& r0) {
    Result<YtFeed> r = r0;
    overlay(r.value.items);
    cb(r);
  }, fetch);
}

void YoutubeRepository::subscriptions(Callback<YtSubscriptions> cb) {
  std::string key = accountKey("subscriptions");
  if (!online() || key.empty()) {
    Result<YtSubscriptions> r;
    r.error = key.empty() ? "Not signed in to YouTube" : "Offline";
    deliver(cb, std::move(r));
    return;
  }
  auto fetch = [this](YtSubscriptions& out, std::string& error) { return fetchSubscriptions(out, error); };
  cachedThenFetch<YtSubscriptions>(key, [this, cb](const Result<YtSubscriptions>& r0) {
    Result<YtSubscriptions> r = r0;
    overlay(r.value.videos.items);
    cb(r);
  }, fetch);
}

void YoutubeRepository::playlist(const std::string& playlistId, Callback<YtPlaylistPage> cb) {
  std::string key = accountKey("playlist/" + playlistId);
  if (!online() || key.empty()) {
    Result<YtPlaylistPage> r;
    r.error = key.empty() ? "Not signed in to YouTube" : "Offline";
    deliver(cb, std::move(r));
    return;
  }
  std::string id = playlistId;
  auto fetch = [this, id](YtPlaylistPage& out, std::string& error) {
    std::string body;
    if (tvPost("browse", innertube::tvBrowseBody("VL" + id), body, error) != Fetch::Ok) return false;
    if (!innertube::parseTvPlaylist(body, out)) {
      error = "Playlist unavailable";
      return false;
    }
    auto& v = out.videos;
    v.erase(std::remove_if(v.begin(), v.end(), [](const Item& it) { return it.kind != ItemKind::Video; }), v.end());
    if (out.playlist.id.empty()) out.playlist.id = youtubePlaylistItemId(id);
    LOGI("youtube: playlist, %zu videos", v.size());
    return true;
  };
  cachedThenFetch<YtPlaylistPage>(key, [this, cb](const Result<YtPlaylistPage>& r0) {
    Result<YtPlaylistPage> r = r0;
    overlay(r.value.videos);
    cb(r);
  }, fetch);
}

void YoutubeRepository::feedMore(const std::string& token, Callback<YtFeed> cb) {
  if (!online() || token.empty() || !signedIn()) {
    Result<YtFeed> r;
    r.error = "Offline";
    deliver(cb, std::move(r));
    return;
  }
  pool_.post([this, token, cb] {
    Result<YtFeed> r;
    std::string body;
    if (tvPost("browse", innertube::tvContinuationBody(token), body, r.error) == Fetch::Ok) {
      r.ok = innertube::parseTvFeed(body, r.value);
      if (!r.ok) r.error = "YouTube sent an answer the app can't read";
    }
    overlay(r.value.items);
    deliver(cb, std::move(r));
  });
}

void YoutubeRepository::forgetAccount() {
  if (store_) store_->erasePrefixed("yt/acct/");
  ++version_;
}

void YoutubeRepository::search(const std::string& query, Callback<YtFeed> cb) {
  if (!online()) {
    pool_.post([this, cb, query] {
      Result<YtFeed> r;
      r.ok = true;
      std::vector<std::string> want = words(query);
      for (auto& e : downloaded()) {
        std::string hay = lower(e.item.name + " " + e.item.channel);
        bool all = !want.empty();
        for (auto& w : want) all &= hay.find(w) != std::string::npos;
        if (all) r.value.items.push_back(e.item);
      }
      deliver(cb, std::move(r));
    });
    return;
  }
  std::string q = query;
  auto fetch = [this, q](YtFeed& out, std::string& error) {
    std::string body;
    std::string visitor;
    {
      std::lock_guard<std::mutex> lock(mu_);
      visitor = visitor_;
    }
    if (post("search", innertube::searchBody(q, visitor), body, error) != Fetch::Ok) return false;
    if (!innertube::parseSearch(body, out)) {
      error = "YouTube sent an answer the app can't read";
      return false;
    }
    LOGI("youtube: search, %zu results", out.items.size());
    return true;
  };
  cachedThenFetch<YtFeed>("yt/search/" + lower(q), [this, cb](const Result<YtFeed>& r0) {
    Result<YtFeed> r = r0;
    overlay(r.value.items);
    cb(r);
  }, fetch);
}

void YoutubeRepository::video(const std::string& videoId, Callback<YtVideoPage> cb) {
  std::string id = "yt:" + videoId;
  // A download answers offline, and fills in what InnerTube leaves out
  // (the length) online.
  auto fromDownload = [this, id](YtVideoPage& page) {
    std::vector<DownloadEntry> dl = downloaded();
    auto it = std::find_if(dl.begin(), dl.end(), [&](const DownloadEntry& e) { return e.item.id == id; });
    if (it == dl.end()) return false;
    page.video = it->item;
    page.channel = channelOf(page.video);
    for (auto& e : dl)
      if (e.item.id != id && !page.video.channel.empty() && e.item.channel == page.video.channel)
        page.related.push_back(e.item);
    return true;
  };
  if (!online()) {
    pool_.post([this, cb, fromDownload] {
      Result<YtVideoPage> r;
      r.ok = fromDownload(r.value);
      if (!r.ok) r.error = "Not downloaded";
      deliver(cb, std::move(r));
    });
    return;
  }
  auto fetch = [this, videoId](YtVideoPage& out, std::string& error) {
    std::string body, visitor;
    {
      std::lock_guard<std::mutex> lock(mu_);
      visitor = visitor_;
    }
    if (post("next", innertube::nextBody(videoId, visitor), body, error) != Fetch::Ok) return false;
    if (!innertube::parseNext(body, out) || out.video.name.empty()) {
      error = "Video unavailable";
      return false;
    }
    return true;
  };
  cachedThenFetch<YtVideoPage>("yt/video/" + videoId, [this, cb, fromDownload](const Result<YtVideoPage>& r0) {
    Result<YtVideoPage> r = r0;
    YtVideoPage local;
    bool have = fromDownload(local);
    if (!r.ok && have && r.final && !r.cached) {
      // YouTube did not answer: the download's copy.
      r.ok = true;
      r.value = local;
    } else if (r.ok && have) {
      if (r.value.video.runtime <= 0) r.value.video.runtime = local.video.runtime;
    }
    if (r.ok && r.value.video.runtime <= 0) {
      // Played here before: yt-dlp gave the length then.
      for (auto& seen : loadList(kRecentKey))
        if (seen.id == r.value.video.id && seen.runtime > 0) r.value.video.runtime = seen.runtime;
    }
    overlay(r.value.video);
    overlay(r.value.related);
    cb(r);
  }, fetch);
}

void YoutubeRepository::channel(const std::string& channelId, Callback<YtChannelPage> cb) {
  std::string cid = channelId;
  auto fromDownloads = [this, cid](YtChannelPage& page) {
    for (auto& e : downloaded())
      if (e.item.channelId == cid) {
        if (page.channel.name.empty()) page.channel = channelOf(e.item);
        page.videos.push_back(e.item);
      }
    return !page.videos.empty();
  };
  if (!online()) {
    pool_.post([this, cb, fromDownloads] {
      Result<YtChannelPage> r;
      r.ok = fromDownloads(r.value);
      if (!r.ok) r.error = "Nothing from this channel is downloaded";
      deliver(cb, std::move(r));
    });
    return;
  }
  auto fetch = [this, cid](YtChannelPage& out, std::string& error) {
    std::string body, visitor;
    {
      std::lock_guard<std::mutex> lock(mu_);
      visitor = visitor_;
    }
    if (post("browse", innertube::browseBody(cid, innertube::kVideosTab, visitor), body, error) != Fetch::Ok)
      return false;
    if (!innertube::parseChannel(body, out)) {
      error = "Channel unavailable";
      return false;
    }
    if (out.channel.channelId.empty()) {
      out.channel.channelId = cid;
      out.channel.id = youtubeChannelItemId(cid);
    }
    return true;
  };
  cachedThenFetch<YtChannelPage>("yt/channel/" + cid, [this, cb, fromDownloads](const Result<YtChannelPage>& r0) {
    Result<YtChannelPage> r = r0;
    if (!r.ok && r.final && !r.cached) {
      YtChannelPage local;
      if (fromDownloads(local)) {
        r.ok = true;
        r.value = local;
      }
    }
    overlay(r.value.videos);
    cb(r);
  }, fetch);
}

void YoutubeRepository::more(const std::string& endpoint, const std::string& token, const Item* channel,
                             Callback<YtFeed> cb) {
  if (!online() || token.empty()) {
    Result<YtFeed> r;
    r.error = "Offline";
    deliver(cb, std::move(r));
    return;
  }
  Item ch = channel ? *channel : Item{};
  bool fill = channel != nullptr;
  pool_.post([this, endpoint, token, ch, fill, cb] {
    Result<YtFeed> r;
    std::string body, visitor;
    {
      std::lock_guard<std::mutex> lock(mu_);
      visitor = visitor_;
    }
    if (post(endpoint, innertube::continuationBody(token, visitor), body, r.error) == Fetch::Ok) {
      r.ok = innertube::parseMore(body, r.value);
      if (!r.ok) r.error = "YouTube sent an answer the app can't read";
    }
    for (Item& v : r.value.items)
      if (fill && v.kind == ItemKind::Video) {
        if (v.channel.empty()) v.channel = ch.name;
        if (v.channelId.empty()) v.channelId = ch.channelId;
        if (!v.channelThumb.valid()) v.channelThumb = ch.primary;
      }
    overlay(r.value.items);
    deliver(cb, std::move(r));
  });
}

std::string YoutubeRepository::visitor() const {
  std::lock_guard<std::mutex> lock(mu_);
  return visitor_;
}

bool YoutubeRepository::fetchFirstComments(const std::string& videoId, YtComments& out, std::string& error) {
  std::string body;
  if (post("next", innertube::nextBody(videoId, visitor()), body, error) != Fetch::Ok) return false;
  YtVideoPage page;
  if (!innertube::parseNext(body, page)) {
    error = "Video unavailable";
    return false;
  }
  out = {};
  if (page.comments.token.empty()) {
    out.message = page.comments.message;
    out.count = page.comments.count;
    return true;
  }
  if (post("next", innertube::continuationBody(page.comments.token, visitor()), body, error) != Fetch::Ok) return false;
  if (!innertube::parseComments(body, out)) {
    error = "YouTube sent an answer the app can't read";
    return false;
  }
  if (out.sorts.empty()) out.sorts = page.comments.sorts;
  if (out.count.empty()) out.count = page.comments.count;
  return true;
}

bool YoutubeRepository::loadSaved(const std::string& videoId, YtComments& out) const {
  std::string dir = hooks_.downloadDir ? hooks_.downloadDir("yt:" + videoId) : std::string();
  std::string text;
  if (dir.empty() || !readText(dir + "/" + kCommentsFile, text) || !deserialize(text, out)) return false;
  out.saved = true;
  out.more.clear();
  for (auto& c : out.items) {
    c.repliesToken.clear();
    if (!c.avatarFile.empty()) {
      c.avatarFile = dir + "/" + c.avatarFile;
      if (::access(c.avatarFile.c_str(), R_OK) != 0) c.avatarFile.clear();
    }
  }
  return true;
}

bool YoutubeRepository::hasSavedComments(const std::string& videoId) const {
  std::string dir = hooks_.downloadDir ? hooks_.downloadDir("yt:" + videoId) : std::string();
  return !dir.empty() && ::access((dir + "/" + kCommentsFile).c_str(), R_OK) == 0;
}

void YoutubeRepository::comments(const std::string& videoId, const std::string& token, bool firstPage,
                                 Callback<YtComments> cb) {
  bool on = online();
  pool_.post([this, videoId, token, firstPage, on, cb] {
    Result<YtComments> r;
    if (on) {
      std::string body;
      if (token.empty()) {
        r.ok = fetchFirstComments(videoId, r.value, r.error);
      } else if (post("next", innertube::continuationBody(token, visitor()), body, r.error) == Fetch::Ok) {
        r.ok = innertube::parseComments(body, r.value);
        if (!r.ok) r.error = "YouTube sent an answer the app can't read";
      }
      if (r.ok) LOGI("youtube: comments, %zu", r.value.items.size());
    } else {
      r.error = "Offline";
    }
    if (!r.ok && firstPage) {
      YtComments saved;
      if (loadSaved(videoId, saved)) {
        r.ok = true;
        r.error.clear();
        r.value = std::move(saved);
      } else if (!on) {
        r.error = "Comments are not kept with this download";
      }
    }
    deliver(cb, std::move(r));
  });
}

bool YoutubeRepository::saveComments(const std::string& videoId, const std::string& dir,
                                     const std::shared_ptr<std::atomic<bool>>& cancel) {
  std::string path = dir + "/" + kCommentsFile;
  if (::access(path.c_str(), R_OK) == 0) return true;
  if (!networkAllowed_ || steadyMs() < unreachableUntil_ || *cancel_) return false;
  YtComments page;
  std::string error;
  if (!fetchFirstComments(videoId, page, error)) {
    LOGW("youtube: comments for the download: %s", error.c_str());
    return false;
  }
  page.saved = true;
  page.more.clear();
  page.sorts.clear();
  if (page.items.size() > kSavedComments) page.items.resize(kSavedComments);
  // The authors' pictures, small (88 px), next to the list.
  std::error_code ec;
  std::filesystem::create_directories(dir + "/comments", ec);
  for (size_t i = 0; i < page.items.size(); ++i) {
    YtComment& c = page.items[i];
    c.repliesToken.clear();
    if (!c.avatar.valid() || (cancel && *cancel) || *cancel_) continue;
    net::Request req;
    req.url = c.avatar.tag;
    req.connectTimeoutMs = 4000;
    req.timeoutMs = 10000;
    req.cancel = cancel_;
    net::Response res = transport_->send(req);
    std::string name = "comments/" + std::to_string(i) + ".img";
    if (res.ok() && !res.body.empty() && writeAtomic(dir + "/" + name, res.body)) c.avatarFile = name;
  }
  if (cancel && *cancel) return false;
  if (!writeAtomic(path, serialize(page))) return false;
  LOGI("youtube: kept %zu comments with the download", page.items.size());
  return true;
}

}  // namespace mt::media
