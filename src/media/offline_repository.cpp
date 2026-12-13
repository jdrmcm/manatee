#include "media/offline_repository.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

#include "media/media_url.h"

namespace mt::media {

namespace {

// What is on disk, with local progress applied. Items on a card that is
// out stay listed (they play once it is back).
struct Library {
  std::vector<Item> movies;
  std::map<std::string, std::vector<Item>> episodes;  // by series, in order
  std::map<std::string, Item> series, seasons;
  std::map<std::string, int64_t> added;               // item or series id: newest completion
  std::map<std::string, int64_t> touched;             // item id: last local save
};

bool before(const Item& a, const Item& b) {
  if (a.parentIndex != b.parentIndex) return a.parentIndex < b.parentIndex;
  if (a.index != b.index) return a.index < b.index;
  return a.name < b.name;
}

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

Library build(const DownloadManager& dl, const LocalStates& states) {
  Library lib;
  std::map<std::string, Item> meta;
  for (auto& m : dl.meta()) meta[m.id] = m;
  for (auto& e : dl.entries()) {
    if (e.state != DownloadState::Done && e.state != DownloadState::Unavailable) continue;
    // Web videos list in the downloads view only, not with the library.
    if (isWebId(e.item.id)) continue;
    Item it = e.item;
    states.apply(it, false);
    LocalState ls;
    if (states.get(it.id, ls)) lib.touched[it.id] = ls.updated;
    if (it.kind == ItemKind::Episode && !it.seriesId.empty()) {
      lib.episodes[it.seriesId].push_back(it);
      int64_t& a = lib.added[it.seriesId];
      a = std::max(a, e.completed);
      if (!lib.series.count(it.seriesId)) {
        Item s;
        auto m = meta.find(it.seriesId);
        if (m != meta.end()) {
          s = m->second;
        } else {
          s.id = it.seriesId;
          s.kind = ItemKind::Series;
          s.name = it.seriesName;
          s.primary = it.seriesPrimary;
          s.backdrop = it.backdrop;
          s.logo = it.logo;
        }
        lib.series[s.id] = s;
      }
      if (!it.seasonId.empty() && !lib.seasons.count(it.seasonId)) {
        Item s;
        auto m = meta.find(it.seasonId);
        if (m != meta.end()) {
          s = m->second;
        } else {
          s.id = it.seasonId;
          s.kind = ItemKind::Season;
          s.name = it.seasonName.empty() ? "Season " + std::to_string(it.parentIndex) : it.seasonName;
          s.index = it.parentIndex;
          s.seriesId = it.seriesId;
          s.primary = it.seriesPrimary;
        }
        lib.seasons[s.id] = s;
      }
    } else {
      lib.movies.push_back(it);
      lib.added[it.id] = e.completed;
    }
  }
  // Show and season counts cover what was downloaded.
  for (auto& [sid, eps] : lib.episodes) {
    std::sort(eps.begin(), eps.end(), before);
    Item& s = lib.series[sid];
    int unplayed = 0;
    std::set<std::string> seasonIds;
    for (auto& e : eps) {
      unplayed += e.user.played ? 0 : 1;
      seasonIds.insert(e.seasonId);
    }
    s.user.unplayedCount = unplayed;
    s.user.played = unplayed == 0;
    s.user.position = 0;
    s.childCount = int(seasonIds.size());
  }
  for (auto& [id, season] : lib.seasons) {
    int unplayed = 0, n = 0;
    for (auto& e : lib.episodes[season.seriesId])
      if (e.seasonId == id) ++n, unplayed += e.user.played ? 0 : 1;
    season.user.unplayedCount = unplayed;
    season.user.played = unplayed == 0;
    season.childCount = n;
  }
  return lib;
}

std::vector<Item> showList(const Library& lib) {
  std::vector<Item> out;
  for (auto& [id, s] : lib.series) out.push_back(s);
  return out;
}

void sortByName(std::vector<Item>& v) {
  std::sort(v.begin(), v.end(), [](const Item& a, const Item& b) { return lower(a.name) < lower(b.name); });
}

// The episode to watch next in one show: one in progress, else the one
// after the last played. Nothing for a show not started.
const Item* nextIn(const std::vector<Item>& eps) {
  int last = -1;
  for (int i = 0; i < int(eps.size()); ++i) {
    if (resumable(eps[i])) return &eps[i];
    if (eps[i].user.played) last = i;
  }
  if (last < 0) return nullptr;
  for (int i = last + 1; i < int(eps.size()); ++i)
    if (!eps[i].user.played) return &eps[i];
  return nullptr;
}

}  // namespace

OfflineRepository::OfflineRepository(DownloadManager* downloads, LocalStates* states, MainQueue* main)
    : downloads_(downloads), states_(states), main_(main) {}

OfflineRepository::~OfflineRepository() { *alive_ = false; }

template <class T>
void OfflineRepository::deliver(const Callback<T>& cb, Result<T> r) {
  if (!cb) return;
  std::weak_ptr<bool> alive = alive_;
  main_->post([alive, cb, r = std::move(r)] {
    if (auto a = alive.lock(); a && *a) cb(r);
  });
}

template <class T>
static Result<T> ok(T v) {
  Result<T> r;
  r.value = std::move(v);
  r.ok = true;
  return r;
}

template <class T>
static Result<T> fail(const char* why) {
  Result<T> r;
  r.error = why;
  return r;
}

void OfflineRepository::home(Callback<Home> cb) {
  Library lib = build(*downloads_, *states_);
  Home h;
  std::vector<Item> shows = showList(lib);
  if (!lib.movies.empty()) {
    Item l;
    l.id = kMovies;
    l.kind = ItemKind::Library;
    l.name = "Movies";
    l.collectionType = "movies";
    h.libraries.push_back(l);
  }
  if (!shows.empty()) {
    Item l;
    l.id = kShows;
    l.kind = ItemKind::Library;
    l.name = "Shows";
    l.collectionType = "tvshows";
    h.libraries.push_back(l);
  }
  // Continue Watching: started items, last touched first.
  std::vector<Item> resume;
  for (auto& m : lib.movies)
    if (resumable(m)) resume.push_back(m);
  for (auto& [sid, eps] : lib.episodes)
    for (auto& e : eps)
      if (resumable(e)) resume.push_back(e);
  auto touched = [&](const Item& i) {
    auto t = lib.touched.find(i.id);
    return t == lib.touched.end() ? 0 : t->second;
  };
  std::stable_sort(resume.begin(), resume.end(), [&](auto& a, auto& b) { return touched(a) > touched(b); });
  // Next Up: shows under way, next episode not started.
  std::vector<Item> next;
  for (auto& [sid, eps] : lib.episodes)
    if (const Item* n = nextIn(eps); n && !resumable(*n)) next.push_back(*n);
  std::stable_sort(next.begin(), next.end(), [&](auto& a, auto& b) {
    int64_t ta = 0, tb = 0;
    for (auto& e : lib.episodes[a.seriesId]) ta = std::max(ta, touched(e));
    for (auto& e : lib.episodes[b.seriesId]) tb = std::max(tb, touched(e));
    return ta > tb;
  });
  // Recently added: newest download first, a show once.
  std::vector<std::pair<int64_t, Item>> recent;
  for (auto& m : lib.movies) recent.push_back({lib.added[m.id], m});
  for (auto& s : shows) recent.push_back({lib.added[s.id], s});
  std::stable_sort(recent.begin(), recent.end(), [](auto& a, auto& b) { return a.first > b.first; });
  std::vector<Item> latest;
  for (auto& [t, it] : recent)
    if (latest.size() < 16) latest.push_back(it);

  if (!resume.empty()) h.rows.push_back({"resume", "Continue Watching", RowKind::ContinueWatching, {}, resume});
  if (!next.empty()) h.rows.push_back({"nextup", "Next Up", RowKind::NextUp, {}, next});
  if (!latest.empty()) h.rows.push_back({"latest", "Recently Added", RowKind::RecentlyAdded, {}, latest});
  std::vector<Item> movies = lib.movies;
  sortByName(movies);
  sortByName(shows);
  if (!movies.empty()) h.rows.push_back({std::string("lib-") + kMovies, "Movies", RowKind::Library, kMovies, movies});
  if (!shows.empty()) h.rows.push_back({std::string("lib-") + kShows, "Shows", RowKind::Library, kShows, shows});
  for (auto& [t, it] : recent) {
    if (h.featured.size() >= 6) break;
    if (it.backdrop.valid() && !it.overview.empty()) h.featured.push_back(it);
  }
  deliver<Home>(cb, ok(std::move(h)));
}

void OfflineRepository::item(const std::string& id, Callback<Item> cb) {
  if (id == kMovies || id == kShows) {
    Item l;
    l.id = id;
    l.kind = ItemKind::Library;
    l.name = id == kMovies ? "Movies" : "Shows";
    l.collectionType = id == kMovies ? "movies" : "tvshows";
    return deliver<Item>(cb, ok(l));
  }
  Library lib = build(*downloads_, *states_);
  for (auto& m : lib.movies)
    if (m.id == id) return deliver<Item>(cb, ok(m));
  if (auto s = lib.series.find(id); s != lib.series.end()) return deliver<Item>(cb, ok(s->second));
  if (auto s = lib.seasons.find(id); s != lib.seasons.end()) return deliver<Item>(cb, ok(s->second));
  for (auto& [sid, eps] : lib.episodes)
    for (auto& e : eps)
      if (e.id == id) return deliver<Item>(cb, ok(e));
  deliver<Item>(cb, fail<Item>("not downloaded"));
}

void OfflineRepository::seasons(const std::string& seriesId, Callback<std::vector<Item>> cb) {
  Library lib = build(*downloads_, *states_);
  std::vector<Item> out;
  for (auto& [id, s] : lib.seasons)
    if (s.seriesId == seriesId) out.push_back(s);
  std::sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return a.index < b.index; });
  deliver<std::vector<Item>>(cb, ok(std::move(out)));
}

void OfflineRepository::episodes(const std::string& seriesId, const std::string& seasonId,
                                 Callback<std::vector<Item>> cb) {
  Library lib = build(*downloads_, *states_);
  std::vector<Item> out;
  for (auto& e : lib.episodes[seriesId])
    if (e.seasonId == seasonId) out.push_back(e);
  deliver<std::vector<Item>>(cb, ok(std::move(out)));
}

void OfflineRepository::nextUp(const std::string& seriesId, Callback<Item> cb) {
  Library lib = build(*downloads_, *states_);
  if (const Item* n = nextIn(lib.episodes[seriesId])) return deliver<Item>(cb, ok(*n));
  deliver<Item>(cb, fail<Item>("none"));
}

void OfflineRepository::nextEpisode(const Item& ep, Callback<Item> cb) {
  Library lib = build(*downloads_, *states_);
  auto& eps = lib.episodes[ep.seriesId];
  for (size_t i = 0; i + 1 < eps.size(); ++i)
    if (eps[i].id == ep.id) return deliver<Item>(cb, ok(eps[i + 1]));
  deliver<Item>(cb, fail<Item>("none"));
}

void OfflineRepository::libraryPage(const LibraryQuery& q, Callback<ItemPage> cb) {
  Library lib = build(*downloads_, *states_);
  std::vector<Item> all = q.libraryId == kShows ? showList(lib) : lib.movies;
  std::vector<Item> v;
  for (auto& it : all) {
    if (!q.genre.empty() && std::find(it.genres.begin(), it.genres.end(), q.genre) == it.genres.end()) continue;
    if (q.decade > 0 && (it.year < q.decade || it.year >= q.decade + 10)) continue;
    bool started = resumable(it) || (it.kind == ItemKind::Series && !it.user.played &&
                                   it.user.unplayedCount < int(lib.episodes[it.id].size()));
    if (q.watched == WatchFilter::Unwatched && it.user.played) continue;
    if (q.watched == WatchFilter::Watched && !it.user.played) continue;
    if (q.watched == WatchFilter::InProgress && !started) continue;
    v.push_back(it);
  }
  auto key = [&](const Item& it) -> double {
    switch (q.sort) {
      case SortBy::Added: return double(lib.added[it.id]);
      case SortBy::Year: return it.year;
      case SortBy::Rating: return it.communityRating;
      case SortBy::Name: return 0;
    }
    return 0;
  };
  sortByName(v);
  if (q.sort != SortBy::Name)
    std::stable_sort(v.begin(), v.end(), [&](const Item& a, const Item& b) { return key(a) < key(b); });
  if (q.descending) std::reverse(v.begin(), v.end());
  ItemPage page;
  page.start = q.start;
  page.total = int(v.size());
  for (int i = q.start; i < int(v.size()) && i < q.start + q.limit; ++i) page.items.push_back(v[i]);
  deliver<ItemPage>(cb, ok(std::move(page)));
}

void OfflineRepository::genres(const std::string& libraryId, Callback<std::vector<std::string>> cb) {
  Library lib = build(*downloads_, *states_);
  std::set<std::string> g;
  for (auto& it : libraryId == kShows ? showList(lib) : lib.movies)
    for (auto& x : it.genres) g.insert(x);
  deliver<std::vector<std::string>>(cb, ok(std::vector<std::string>(g.begin(), g.end())));
}

void OfflineRepository::search(const std::string& text, Callback<std::vector<SearchResult>> cb) {
  Library lib = build(*downloads_, *states_);
  std::string q = lower(text);
  std::vector<SearchResult> out, eps;
  auto hit = [&](const Item& it) { return lower(it.name).find(q) != std::string::npos; };
  std::vector<Item> top = lib.movies;
  for (auto& s : showList(lib)) top.push_back(s);
  sortByName(top);
  for (auto& it : top)
    if (hit(it)) out.push_back({SearchResult::Source::Library, it});
  for (auto& [sid, list] : lib.episodes)
    for (auto& e : list)
      if (hit(e)) eps.push_back({SearchResult::Source::Library, e});
  out.insert(out.end(), eps.begin(), eps.end());
  deliver<std::vector<SearchResult>>(cb, ok(std::move(out)));
}

void OfflineRepository::playable(const Item& item, Callback<Playable> cb) {
  Playable p;
  std::string why;
  if (!downloads_->localPlayable(item.id, p, &why)) return deliver<Playable>(cb, fail<Playable>("not available"));
  states_->apply(p.item, false);
  const Item& it = p.item;
  if (resumable(it))
    p.startPosition = it.user.position;
  deliver<Playable>(cb, ok(std::move(p)));
}

ImageRequest OfflineRepository::image(const ImageRef& ref, int) const {
  ImageRequest r;
  std::string path = downloads_->artPath(ref);
  if (path.empty()) return r;
  r.key = "off/" + DownloadManager::artName(ref);
  r.url = path;
  return r;
}

ImageRequest OfflineRepository::trickplayTile(const Playable& p, int tile) const {
  ImageRequest r;
  std::string path = downloads_->trickplayPath(p.item.id, tile);
  if (path.empty()) return r;
  r.key = "offtrick/" + p.item.id + "/" + std::to_string(tile);
  r.url = path;
  return r;
}

void OfflineRepository::savePosition(const Playable& p, double position) {
  LocalState l;
  bool played = states_->get(p.item.id, l) && l.dirty ? l.played : p.item.user.played;
  states_->save(p.item.id, position, played);
}

void OfflineRepository::reportProgress(const Playable& p, double position, bool) { savePosition(p, position); }

// The same resume rule as online (media/model.h), so progress made here
// syncs the same way later.
void OfflineRepository::reportStop(const Playable& p, double position) {
  StopResult r = stopResult(position, p.item.runtime);
  if (r == StopResult::Played)
    states_->save(p.item.id, 0, true);
  else
    savePosition(p, r == StopResult::NoResume ? 0 : position);
}

void OfflineRepository::setPlayed(const std::string& itemId, bool played, Callback<UserState> cb) {
  states_->save(itemId, 0, played);
  UserState u;
  u.played = played;
  deliver<UserState>(cb, ok(u));
}

}  // namespace mt::media
