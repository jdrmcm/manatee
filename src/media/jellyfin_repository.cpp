#include "media/jellyfin_repository.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <random>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "media/jellyfin_api.h"

namespace mt::media {

using nlohmann::json;

namespace {

constexpr int kRowLimit = 16;

json parseJson(const std::string& s) { return json::parse(s, nullptr, false); }

bool parseItemList(const std::string& body, std::vector<Item>& out) {
  json j = parseJson(body);
  if (j.is_discarded()) return false;
  out = jf::parseItems(j);
  return true;
}

const char* imageTypeName(ImageKind k) {
  switch (k) {
    case ImageKind::Primary: return "Primary";
    case ImageKind::Backdrop: return "Backdrop";
    case ImageKind::Thumb: return "Thumb";
    case ImageKind::Logo: return "Logo";
    case ImageKind::Chapter: return "Chapter";
  }
  return "Primary";
}

std::string subtitleExt(const std::string& codec) {
  if (codec == "subrip" || codec == "srt") return "srt";
  if (codec == "ass") return "ass";
  if (codec == "ssa") return "ssa";
  if (codec == "webvtt" || codec == "vtt") return "vtt";
  return codec.empty() ? "srt" : codec;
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

bool wantedLibrary(const Item& v) {
  const std::string& t = v.collectionType;
  return t.empty() || t == "movies" || t == "tvshows" || t == "homevideos" || t == "mixed" || t == "musicvideos";
}

std::string libraryTypes(const std::string& collectionType) {
  return collectionType == "movies" ? "Movie" : collectionType == "tvshows" ? "Series" : "Movie,Series,Video";
}

}  // namespace

JellyfinRepository::JellyfinRepository(Session session, CacheStore* store, net::Transport* transport,
                                       MainQueue* main, int threads, std::shared_ptr<ServerBase> base)
    : session_(std::move(session)),
      base_(base ? std::move(base) : std::make_shared<ServerBase>(session_.serverUrl, std::string())),
      store_(store),
      transport_(transport),
      main_(main),
      pool_(threads, "mt-jellyfin") {
  authHeader_ = jf::authHeader(jf::deviceName(), session_.deviceId, kVersion, session_.accessToken);
}

JellyfinRepository::~JellyfinRepository() {
  *alive_ = false;
  pool_.clear();
  reports_.clear();
  *cancel_ = true;
}

void JellyfinRepository::flush(int ms) {
  auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  reports_.waitIdle(ms);
  int left = int(std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count());
  pool_.waitIdle(std::max(0, left));
}

net::Response JellyfinRepository::send(net::Request r, const std::string& path) {
  std::string used = base_->url();
  r.url = used + path;
  net::Response res = transport_->send(r);
  if (res.status == 0 && !res.error.empty() && !*cancel_ && onNetError) {
    onNetError(used);
    std::string now = base_->url();
    if (now != used) {
      r.url = now + path;
      res = transport_->send(r);
    }
  }
  markReachable(res);
  return res;
}

net::Response JellyfinRepository::get(const std::string& path, int timeoutMs) {
  net::Request r;
  r.headers = {authHeader_, "Accept: application/json"};
  r.timeoutMs = timeoutMs;
  r.cancel = cancel_;
  net::Response res = send(r, path);
  if (!res.ok()) LOGD("GET failed (%d %s)", res.status, res.error.c_str());
  return res;
}

net::Response JellyfinRepository::post(const std::string& path, const std::string& body) {
  net::Request r;
  r.method = "POST";
  r.headers = {authHeader_, "Content-Type: application/json"};
  r.body = body;
  r.cancel = cancel_;
  return send(r, path);
}

void JellyfinRepository::markReachable(const net::Response& r) { reachable_ = r.error.empty() && r.status != 0; }

template <class T>
void JellyfinRepository::deliver(const Callback<T>& cb, Result<T> r) {
  std::weak_ptr<bool> alive = alive_;
  main_->post([alive, cb, r = std::move(r)] {
    if (auto a = alive.lock(); a && *a) cb(r);
  });
}

template <class T>
void JellyfinRepository::cachedGet(const std::string& key, const std::string& path,
                                   std::function<bool(const std::string&, T&)> parse, Callback<T> cb) {
  pool_.post([this, key, path, parse, cb] {
    bool hadCache = false;
    if (!key.empty() && store_) {
      std::string s;
      T v;
      if (store_->get(key, s) && deserialize(s, v)) {
        hadCache = true;
        deliver<T>(cb, {std::move(v), true, true, false, {}});
      }
    }
    net::Response res = get(path);
    T v;
    if (res.ok() && parse(res.body, v)) {
      if (!key.empty() && store_) store_->put(key, serialize(v));
      deliver<T>(cb, {std::move(v), true, false, true, {}});
    } else {
      deliver<T>(cb, {T{}, false, hadCache, true, res.error.empty() ? "server error" : res.error});
    }
  });
}

template <class T>
void JellyfinRepository::cachedFetch(const std::string& key, std::function<bool(T&)> fetch, Callback<T> cb) {
  pool_.post([this, key, fetch, cb] {
    bool hadCache = false;
    if (store_) {
      std::string s;
      T v;
      if (store_->get(key, s) && deserialize(s, v)) {
        hadCache = true;
        deliver<T>(cb, {std::move(v), true, true, false, {}});
      }
    }
    T v;
    if (fetch(v)) {
      if (store_) store_->put(key, serialize(v));
      deliver<T>(cb, {std::move(v), true, false, true, {}});
    } else {
      deliver<T>(cb, {T{}, false, hadCache, true, reachable_ ? "server error" : "unreachable"});
    }
  });
}

void JellyfinRepository::home(Callback<Home> cb) {
  pool_.post([this, cb] {
    const std::string key = "home";
    bool hadCache = false;
    if (store_) {
      std::string s;
      Home h;
      if (store_->get(key, s) && deserialize(s, h)) {
        hadCache = true;
        deliver<Home>(cb, {std::move(h), true, true, false, {}});
      }
    }
    const std::string& u = session_.userId;
    const std::string fields = std::string("&fields=") + jf::kListFields + "&imageTypeLimit=1";
    // First round in parallel: libraries, resume, next up, latest.
    struct Shared {
      std::mutex mu;
      int left = 4;
      bool anyOk = false, viewsOk = false;
      std::string error;
      std::vector<Item> views, resume, nextUp, latest;
      std::vector<std::vector<Item>> libRows;
      int libLeft = 0;
    };
    auto sh = std::make_shared<Shared>();
    auto finish = [this, cb, sh, key, hadCache] {
      // All requests are in: assemble.
      Home h;
      for (auto& v : sh->views)
        if (wantedLibrary(v)) h.libraries.push_back(v);
      if (!sh->resume.empty()) h.rows.push_back({"resume", "Continue Watching", RowKind::ContinueWatching, {}, sh->resume});
      if (!sh->nextUp.empty()) h.rows.push_back({"nextup", "Next Up", RowKind::NextUp, {}, sh->nextUp});
      if (!sh->latest.empty()) h.rows.push_back({"latest", "Recently Added", RowKind::RecentlyAdded, {}, sh->latest});
      for (size_t i = 0; i < h.libraries.size() && i < sh->libRows.size(); ++i)
        if (!sh->libRows[i].empty())
          h.rows.push_back({"lib-" + h.libraries[i].id, h.libraries[i].name, RowKind::Library, h.libraries[i].id,
                            sh->libRows[i]});
      // Featured: recent things with a backdrop and a synopsis.
      auto consider = [&](const std::vector<Item>& items) {
        for (auto& it : items) {
          if (h.featured.size() >= 6) return;
          if (it.kind != ItemKind::Movie && it.kind != ItemKind::Series) continue;
          if (!it.backdrop.valid() || it.overview.empty()) continue;
          bool dup = false;
          for (auto& f : h.featured) dup |= f.id == it.id;
          if (!dup) h.featured.push_back(it);
        }
      };
      consider(sh->latest);
      for (auto& r : sh->libRows) consider(r);
      if (sh->viewsOk) {
        if (store_) store_->put(key, serialize(h));
        deliver<Home>(cb, {std::move(h), true, false, true, {}});
      } else {
        deliver<Home>(cb, {Home{}, false, hadCache, true, sh->error.empty() ? "unreachable" : sh->error});
      }
    };
    auto secondRound = [this, sh, finish, u, fields] {
      std::vector<Item> libs;
      for (auto& v : sh->views)
        if (wantedLibrary(v)) libs.push_back(v);
      sh->libRows.resize(libs.size());
      if (libs.empty()) return finish();
      sh->libLeft = int(libs.size());
      for (size_t i = 0; i < libs.size(); ++i) {
        std::string path = "/Items?userId=" + u + "&parentId=" + libs[i].id + "&recursive=true&includeItemTypes=" +
                           libraryTypes(libs[i].collectionType) +
                           "&sortBy=CommunityRating,SortName&sortOrder=Descending&limit=" +
                           std::to_string(kRowLimit) + fields;
        pool_.post([this, sh, finish, path, i] {
          net::Response r = get(path);
          std::vector<Item> items;
          if (r.ok()) parseItemList(r.body, items);
          bool last;
          {
            std::lock_guard<std::mutex> lock(sh->mu);
            sh->libRows[i] = std::move(items);
            last = --sh->libLeft == 0;
          }
          if (last) finish();
        });
      }
    };
    auto run = [this, sh, secondRound, finish](std::string path, std::vector<Item> Shared::*dest, bool views) {
      pool_.post([this, sh, secondRound, finish, path, dest, views] {
        net::Response r = get(path, views ? 8000 : 15000);
        std::vector<Item> items;
        bool ok = r.ok() && parseItemList(r.body, items);
        bool last;
        {
          std::lock_guard<std::mutex> lock(sh->mu);
          (*sh).*dest = std::move(items);
          if (views) sh->viewsOk = ok;
          if (!ok && sh->error.empty()) sh->error = r.error.empty() ? "server error" : r.error;
          last = --sh->left == 0;
        }
        if (!last) return;
        if (sh->viewsOk)
          secondRound();
        else
          finish();
      });
    };
    run("/UserViews?userId=" + u, &Shared::views, true);
    run("/UserItems/Resume?userId=" + u + "&limit=" + std::to_string(kRowLimit) + "&mediaTypes=Video" + fields,
        &Shared::resume, false);
    run("/Shows/NextUp?userId=" + u + "&limit=" + std::to_string(kRowLimit) +
            "&enableResumable=false&enableRewatching=false" + fields,
        &Shared::nextUp, false);
    run("/Items/Latest?userId=" + u + "&limit=" + std::to_string(kRowLimit + 4) + "&groupItems=true" + fields,
        &Shared::latest, false);
  });
}

void JellyfinRepository::item(const std::string& id, Callback<Item> cb) {
  cachedGet<Item>(
      "item/" + id, "/Items/" + id + "?userId=" + session_.userId + "&fields=" + jf::kDetailFields,
      [](const std::string& body, Item& out) {
        json j = parseJson(body);
        if (!j.is_object()) return false;
        out = jf::parseItem(j);
        return !out.id.empty();
      },
      cb);
}

void JellyfinRepository::seasons(const std::string& seriesId, Callback<std::vector<Item>> cb) {
  cachedGet<std::vector<Item>>("seasons/" + seriesId,
                               "/Shows/" + seriesId + "/Seasons?userId=" + session_.userId +
                                   "&fields=PrimaryImageAspectRatio,ChildCount",
                               parseItemList, cb);
}

void JellyfinRepository::episodes(const std::string& seriesId, const std::string& seasonId,
                                  Callback<std::vector<Item>> cb) {
  cachedGet<std::vector<Item>>("episodes/" + seasonId,
                               "/Shows/" + seriesId + "/Episodes?userId=" + session_.userId + "&seasonId=" + seasonId +
                                   "&fields=Overview,PrimaryImageAspectRatio",
                               parseItemList, cb);
}

void JellyfinRepository::nextUp(const std::string& seriesId, Callback<Item> cb) {
  cachedGet<Item>(
      "nextup/" + seriesId,
      "/Shows/NextUp?userId=" + session_.userId + "&seriesId=" + seriesId +
          "&limit=1&enableResumable=true&enableRewatching=false&fields=Overview,PrimaryImageAspectRatio",
      [](const std::string& body, Item& out) {
        std::vector<Item> items;
        if (!parseItemList(body, items) || items.empty()) return false;
        out = items[0];
        return true;
      },
      cb);
}

void JellyfinRepository::nextEpisode(const Item& ep, Callback<Item> cb) {
  if (ep.kind != ItemKind::Episode || ep.seriesId.empty()) {
    deliver<Item>(cb, {Item{}, false, false, true, "not an episode"});
    return;
  }
  std::string id = ep.id;
  cachedGet<Item>(
      "", "/Shows/" + ep.seriesId + "/Episodes?userId=" + session_.userId + "&startItemId=" + id +
              "&limit=2&fields=Overview,PrimaryImageAspectRatio",
      [id](const std::string& body, Item& out) {
        std::vector<Item> items;
        if (!parseItemList(body, items) || items.size() < 2 || items[0].id != id) return false;
        out = items[1];
        return true;
      },
      cb);
}

void JellyfinRepository::libraryPage(const LibraryQuery& q, Callback<ItemPage> cb) {
  int start = q.start;
  cachedGet<ItemPage>(
      "lib/" + q.key() + "/" + std::to_string(q.start) + "+" + std::to_string(q.limit),
      jf::libraryPath(q, session_.userId),
      [start](const std::string& body, ItemPage& out) {
        json j = parseJson(body);
        if (!j.is_object()) return false;
        out = jf::parsePage(j, start);
        return true;
      },
      cb);
}

void JellyfinRepository::genres(const std::string& libraryId, Callback<std::vector<std::string>> cb) {
  cachedGet<std::vector<std::string>>(
      "genres/" + libraryId, "/Genres?userId=" + session_.userId + "&parentId=" + libraryId + "&sortBy=SortName",
      [](const std::string& body, std::vector<std::string>& out) {
        json j = parseJson(body);
        if (j.is_discarded()) return false;
        out = jf::parseNames(j);
        return true;
      },
      cb);
}

void JellyfinRepository::search(const std::string& text, Callback<std::vector<SearchResult>> cb) {
  std::string path = "/Items?userId=" + session_.userId + "&searchTerm=" + net::urlEncode(text) +
                     "&recursive=true&includeItemTypes=Movie,Series,Episode&limit=48&fields=" + jf::kListFields +
                     "&imageTypeLimit=1";
  cachedGet<std::vector<Item>>("search/" + text, path, parseItemList, [cb](const Result<std::vector<Item>>& r) {
    Result<std::vector<SearchResult>> out;
    out.ok = r.ok;
    out.cached = r.cached;
    out.final = r.final;
    out.error = r.error;
    // Movies and shows first, then episodes, keeping server order within.
    for (int pass = 0; pass < 2; ++pass)
      for (auto& it : r.value)
        if ((it.kind == ItemKind::Episode) == (pass == 1)) {
          SearchResult s;
          s.item = it;
          out.value.push_back(std::move(s));
        }
    cb(out);
  });
}

void JellyfinRepository::languages(const std::string& libraryId, Callback<LibraryLanguages> cb) {
  cachedGet<LibraryLanguages>(
      "langs/" + libraryId, jf::languagesPath(libraryId, session_.userId),
      [](const std::string& body, LibraryLanguages& out) {
        json j = parseJson(body);
        if (j.is_discarded()) return false;
        out = jf::parseLanguages(j);
        return true;
      },
      cb);
}

void JellyfinRepository::similar(const Item& item, Callback<std::vector<Item>> cb) {
  cachedGet<std::vector<Item>>("similar/" + item.id, jf::similarPath(item.id, session_.userId), parseItemList, cb);
}

void JellyfinRepository::extras(const Item& item, Callback<std::vector<Item>> cb) {
  std::string id = item.id;
  // The counts come with the item; skip a request they say is empty.
  bool trailers = item.details.trailerCount != 0, features = item.details.extraCount != 0;
  cachedFetch<std::vector<Item>>("extras/" + id, [this, id, trailers, features](std::vector<Item>& out) {
    out.clear();
    for (bool t : {true, false}) {
      if (t ? !trailers : !features) continue;
      net::Response r = get(jf::extrasPath(id, session_.userId, t));
      std::vector<Item> part;
      if (!r.ok() || !parseItemList(r.body, part)) return false;
      for (Item& x : part) {
        if (t && x.details.extraType.empty()) x.details.extraType = "Trailer";
        out.push_back(std::move(x));
      }
    }
    return true;
  }, cb);
}

void JellyfinRepository::collection(const Item& item, Callback<Row> cb) {
  std::string tmdb = item.details.collectionTmdbId;
  if (tmdb.empty()) {
    deliver<Row>(cb, {Row{}, false, false, true, "in no collection"});
    return;
  }
  cachedFetch<Row>("collection/" + tmdb, [this, tmdb](Row& out) {
    net::Response r = get(jf::boxSetsPath(session_.userId));
    json sets = parseJson(r.body);
    if (!r.ok() || sets.is_discarded()) return false;
    Item box = jf::findBoxSet(sets, tmdb);
    out = {};
    if (box.id.empty()) return true;  // no box set for it: an empty row
    net::Response items = get(jf::boxSetItemsPath(box.id, session_.userId));
    if (!items.ok() || !parseItemList(items.body, out.items)) return false;
    out.id = box.id;
    out.title = box.name;
    return true;
  }, cb);
}

void JellyfinRepository::person(const Person& p, Callback<Item> cb) {
  cachedGet<Item>(
      "person/" + p.id, "/Items/" + p.id + "?userId=" + session_.userId + "&fields=Overview,ProviderIds,ProductionLocations",
      [](const std::string& body, Item& out) {
        json j = parseJson(body);
        if (!j.is_object()) return false;
        out = jf::parseItem(j);
        return !out.id.empty();
      },
      cb);
}

void JellyfinRepository::personItems(const Item& person, Callback<std::vector<Item>> cb) {
  std::string id = person.id, name = person.name;
  cachedFetch<std::vector<Item>>("personitems/" + id, [this, id, name](std::vector<Item>& out) {
    std::string jfId = id;
    if (jfId.rfind("tmdbp:", 0) == 0) {
      // Someone the request service knows: the library's person of that name.
      jfId.clear();
      net::Response r = get(jf::personSearchPath(name, session_.userId));
      json j = parseJson(r.body);
      if (!r.ok() || j.is_discarded()) return false;
      for (const Item& x : jf::parseItems(j))
        if (x.name == name) jfId = x.id;
      out.clear();
      if (jfId.empty()) return true;
    }
    net::Response r = get(jf::personItemsPath(jfId, session_.userId));
    json j = parseJson(r.body);
    if (!r.ok() || j.is_discarded()) return false;
    out = jf::parsePersonItems(j, jfId);
    return true;
  }, cb);
}

void JellyfinRepository::downloadSize(const Item& item, Callback<int64_t> cb) {
  bool group = item.kind == ItemKind::Series || item.kind == ItemKind::Season;
  if (!group && !item.sources.empty() && item.sources[0].size > 0) {
    deliver<int64_t>(cb, {item.sources[0].size, true, false, true, {}});
    return;
  }
  // The same episodes and file DownloadManager::addGroup picks: the first
  // source, played as is.
  std::string path;
  if (group) {
    std::string seriesId = item.kind == ItemKind::Series ? item.id : item.seriesId;
    path = "/Shows/" + seriesId + "/Episodes?userId=" + session_.userId +
           "&isMissing=false&fields=MediaSources&enableImages=false&enableUserData=false";
    if (item.kind == ItemKind::Season) path += "&seasonId=" + item.id;
  } else {
    path = "/Items/" + item.id + "?userId=" + session_.userId + "&fields=MediaSources";
  }
  pool_.post([this, path, group, cb] {
    net::Response r = get(path, 30000);
    json j = parseJson(r.body);
    int64_t total = 0;
    if (r.ok() && !j.is_discarded()) {
      std::vector<Item> items = group ? jf::parseItems(j) : std::vector<Item>{jf::parseItem(j)};
      for (const Item& it : items)
        if (!it.sources.empty() && (!group || it.kind == ItemKind::Episode)) total += it.sources[0].size;
    }
    if (total > 0)
      deliver<int64_t>(cb, {total, true, false, true, {}});
    else
      deliver<int64_t>(cb, {0, false, false, true, r.ok() ? "size unknown" : "server error"});
  });
}

std::string JellyfinRepository::libraryOf(const Item& item) {
  std::string key = jf::libraryKey(item);
  if (key.empty()) return {};
  std::string lib;
  if (store_ && store_->get("libof/" + key, lib) && !lib.empty()) return lib;
  net::Response res = get(jf::ancestorsPath(key, session_.userId), 8000);
  if (!res.ok()) return {};
  lib = jf::parseLibraryId(parseJson(res.body));
  if (store_ && !lib.empty()) store_->put("libof/" + key, lib);
  return lib;
}

void JellyfinRepository::playable(const Item& item, Callback<Playable> cb) {
  std::string id = item.id, want = item.playSourceId;
  pool_.post([this, id, want, cb] {
    net::Response res = get("/Items/" + id + "?userId=" + session_.userId + "&fields=" + jf::kDetailFields);
    Item it;
    if (res.ok()) {
      json j = parseJson(res.body);
      if (j.is_object()) it = jf::parseItem(j);
    }
    if (it.id.empty() || it.sources.empty()) {
      deliver<Playable>(cb, {Playable{}, false, false, true, res.ok() ? "no media" : "unreachable"});
      return;
    }
    it.libraryId = libraryOf(it);
    if (store_) store_->put("item/" + id, serialize(it));
    // Another source asked for: it goes first, so the track choice reads it.
    for (size_t i = 1; i < it.sources.size(); ++i)
      if (!want.empty() && it.sources[i].id == want)
        std::rotate(it.sources.begin(), it.sources.begin() + long(i), it.sources.begin() + long(i) + 1);
    const MediaSource& src = it.sources[0];
    Playable p;
    p.item = it;
    p.mediaSourceId = src.id;
    p.playSessionId = randomHex(32);
    p.url = base_->url() + "/Videos/" + id + "/stream?static=true&mediaSourceId=" + src.id +
            "&playSessionId=" + p.playSessionId + "&deviceId=" + session_.deviceId;
    p.headers = {authHeader_};
    for (auto& s : src.streams) {
      if (s.type != "Subtitle" || !s.external) continue;
      ExternalSubtitle sub;
      sub.url = base_->url() + "/Videos/" + id + "/" + src.id + "/Subtitles/" + std::to_string(s.index) +
                "/0/Stream." + subtitleExt(s.codec);
      sub.title = s.title;
      sub.language = s.language;
      sub.codec = s.codec;
      sub.isDefault = s.isDefault;
      sub.forced = s.forced;
      p.subtitles.push_back(std::move(sub));
    }
    // Resume unless nearly done.
    if (resumable(it))
      p.startPosition = it.user.position;
    p.trickplay = it.trickplay;
    deliver<Playable>(cb, {std::move(p), true, false, true, {}});
  });
}

ImageRequest JellyfinRepository::image(const ImageRef& ref, int maxWidth) const {
  ImageRequest r;
  if (!ref.valid()) return r;
  std::string type = imageTypeName(ref.kind);
  r.key = "img/" + ref.itemId + "/" + type + "/" + std::to_string(ref.index) + "/" + ref.tag + "/" +
          std::to_string(maxWidth);
  r.url = base_->url() + "/Items/" + ref.itemId + "/Images/" + type + "/" + std::to_string(ref.index) +
          "?tag=" + ref.tag + "&maxWidth=" + std::to_string(maxWidth) + "&quality=90";
  return r;
}

ImageRequest JellyfinRepository::trickplayTile(const Playable& p, int tile) const {
  ImageRequest r;
  if (!p.trickplay.valid()) return r;
  std::string w = std::to_string(p.trickplay.width);
  r.key = "trick/" + p.item.id + "/" + p.trickplay.mediaSourceId + "/" + w + "/" + std::to_string(tile);
  r.url = base_->url() + "/Videos/" + p.item.id + "/Trickplay/" + w + "/" + std::to_string(tile) +
          ".jpg?mediaSourceId=" + p.trickplay.mediaSourceId;
  r.headers = {authHeader_};
  return r;
}

void JellyfinRepository::reportStart(const Playable& p, double position, bool paused) {
  json j = {{"ItemId", p.item.id},        {"MediaSourceId", p.mediaSourceId},
            {"PlaySessionId", p.playSessionId}, {"PositionTicks", jf::secondsToTicks(position)},
            {"IsPaused", paused},         {"PlayMethod", "DirectPlay"},
            {"CanSeek", true}};
  if (playerReport) jf::addPlayerReport(j, playerReport(p));
  std::string body = j.dump();
  reports_.post([this, body] { post("/Sessions/Playing", body); });
}

void JellyfinRepository::reportProgress(const Playable& p, double position, bool paused) {
  json j = {{"ItemId", p.item.id},        {"MediaSourceId", p.mediaSourceId},
            {"PlaySessionId", p.playSessionId}, {"PositionTicks", jf::secondsToTicks(position)},
            {"IsPaused", paused},         {"PlayMethod", "DirectPlay"},
            {"CanSeek", true},            {"EventName", "timeupdate"}};
  if (playerReport) jf::addPlayerReport(j, playerReport(p));
  std::string body = j.dump();
  reports_.post([this, body] { post("/Sessions/Playing/Progress", body); });
}

void JellyfinRepository::reportStop(const Playable& p, double position) {
  json j = {{"ItemId", p.item.id},
            {"MediaSourceId", p.mediaSourceId},
            {"PlaySessionId", p.playSessionId},
            {"PositionTicks", jf::secondsToTicks(position)}};
  if (playerReport) {
    PlayerReport r = playerReport(p);
    if (r.valid) {
      json q = json::array();
      for (auto& e : r.queue) q.push_back({{"Id", e.id}, {"PlaylistItemId", e.playlistItemId}});
      j["NowPlayingQueue"] = q;
      if (!r.playlistItemId.empty()) j["PlaylistItemId"] = r.playlistItemId;
    }
  }
  std::string body = j.dump();
  std::string id = p.item.id;
  reports_.post([this, body, id] {
    net::Response res = post("/Sessions/Playing/Stopped", body);
    ++userDataVersion_;
    if (onStopReported) onStopReported(id, res.ok());
  });
}

void JellyfinRepository::setPlayed(const std::string& itemId, bool played, Callback<UserState> cb) {
  pool_.post([this, itemId, played, cb] {
    net::Request r;
    r.method = played ? "POST" : "DELETE";
    r.headers = {authHeader_};
    r.cancel = cancel_;
    net::Response res = send(r, "/UserPlayedItems/" + itemId + "?userId=" + session_.userId);
    Result<UserState> out;
    if (res.ok()) {
      json j = parseJson(res.body);
      out.ok = true;
      out.value = j.is_object() ? jf::parseUserData(j) : UserState{};
      ++userDataVersion_;
    } else {
      out.error = res.error.empty() ? "server error" : res.error;
    }
    if (cb) deliver<UserState>(cb, out);
  });
}

// ---------------------------------------------------------------- sign-in

ServerInfo probeServer(net::Transport& t, const std::string& typed) {
  ServerInfo info;
  std::string base = normalizeServerUrl(typed);
  if (base.empty()) {
    info.error = "Enter a server address";
    return info;
  }
  std::vector<std::string> candidates;
  std::string hostPart = base.substr(base.find("://") + 3);
  bool typedScheme = typed.find("://") != std::string::npos;
  // No scheme typed: try https first, then plain http.
  if (!typedScheme) candidates.push_back("https://" + hostPart);
  candidates.push_back(base);
  // No port given: also try Jellyfin's default.
  if (hostPart.find(':') == std::string::npos && hostPart.find('/') == std::string::npos)
    candidates.push_back(base + ":8096");
  for (auto& url : candidates) {
    net::Request r;
    r.url = url + "/System/Info/Public";
    r.connectTimeoutMs = 3000;
    r.timeoutMs = 6000;
    net::Response res = t.send(r);
    if (!res.ok()) {
      info.error = res.error.empty() ? "Not a Jellyfin server" : "Server not reachable";
      continue;
    }
    json j = parseJson(res.body);
    if (!j.is_object() || !j.contains("Id")) {
      info.error = "Not a Jellyfin server";
      continue;
    }
    info.ok = true;
    info.url = url;
    // Follow redirects (http to https, a path prefix) for every later call.
    const std::string tail = "/System/Info/Public";
    if (res.effectiveUrl.size() > tail.size() &&
        res.effectiveUrl.compare(res.effectiveUrl.size() - tail.size(), tail.size(), tail) == 0)
      info.url = normalizeServerUrl(res.effectiveUrl.substr(0, res.effectiveUrl.size() - tail.size()));
    info.id = j.value("Id", "");
    info.name = j.value("ServerName", "");
    info.version = j.value("Version", "");
    info.error.clear();
    return info;
  }
  return info;
}

QuickConnectStart quickConnectInitiate(net::Transport& t, const std::string& serverUrl, const std::string& deviceId) {
  QuickConnectStart out;
  net::Request r;
  r.method = "POST";
  r.url = serverUrl + "/QuickConnect/Initiate";
  r.headers = {jf::authHeader(jf::deviceName(), deviceId, JellyfinRepository::kVersion, "")};
  r.timeoutMs = 8000;
  net::Response res = t.send(r);
  if (res.status == 401 || res.status == 403) {
    out.error = "Quick Connect is off on this server";
    return out;
  }
  json j = parseJson(res.body);
  if (!res.ok() || !j.is_object()) {
    out.error = res.error.empty() ? "Quick Connect failed" : "Server not reachable";
    return out;
  }
  out.code = j.value("Code", "");
  out.secret = j.value("Secret", "");
  out.ok = !out.code.empty() && !out.secret.empty();
  if (!out.ok) out.error = "Quick Connect failed";
  return out;
}

int quickConnectPoll(net::Transport& t, const std::string& serverUrl, const std::string& deviceId,
                     const std::string& secret) {
  net::Request r;
  r.url = serverUrl + "/QuickConnect/Connect?secret=" + net::urlEncode(secret);
  r.headers = {jf::authHeader(jf::deviceName(), deviceId, JellyfinRepository::kVersion, "")};
  r.timeoutMs = 8000;
  net::Response res = t.send(r);
  if (res.status == 404 || res.status == 401 || res.status == 403) return -1;
  if (!res.ok()) return 0;  // network hiccup: keep waiting
  json j = parseJson(res.body);
  return j.is_object() && j.value("Authenticated", false) ? 1 : 0;
}

bool quickConnectFinish(net::Transport& t, const ServerInfo& server, const std::string& deviceId,
                        const std::string& secret, Session& out, std::string& error) {
  net::Request r;
  r.method = "POST";
  r.url = server.url + "/Users/AuthenticateWithQuickConnect";
  r.headers = {jf::authHeader(jf::deviceName(), deviceId, JellyfinRepository::kVersion, ""),
               "Content-Type: application/json"};
  r.body = json{{"Secret", secret}}.dump();
  r.timeoutMs = 10000;
  net::Response res = t.send(r);
  json j = parseJson(res.body);
  if (!res.ok() || !j.is_object()) {
    error = "Sign-in failed";
    return false;
  }
  Session s;
  s.serverUrl = server.url;
  s.serverId = j.value("ServerId", server.id);
  s.serverName = server.name;
  s.accessToken = j.value("AccessToken", "");
  if (auto u = j.find("User"); u != j.end() && u->is_object()) {
    s.userId = u->value("Id", "");
    s.userName = u->value("Name", "");
  }
  s.deviceId = deviceId;
  if (!s.valid()) {
    error = "Sign-in failed";
    return false;
  }
  out = s;
  return true;
}

}  // namespace mt::media
