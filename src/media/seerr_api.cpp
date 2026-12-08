#include "media/seerr_api.h"

#include <algorithm>
#include <cctype>

#include <nlohmann/json.hpp>

#include "media/sync.h"

namespace mt::media::seerr {

using nlohmann::json;

namespace {

std::string str(const json& j, const char* k) {
  if (!j.is_object()) return {};
  auto it = j.find(k);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}
double num(const json& j, const char* k, double def = 0) {
  if (!j.is_object()) return def;
  auto it = j.find(k);
  return it != j.end() && it->is_number() ? it->get<double>() : def;
}
// Ids come as numbers; a string id is taken as it is.
std::string idText(const json& j, const char* k) {
  if (!j.is_object()) return {};
  auto it = j.find(k);
  if (it == j.end()) return {};
  if (it->is_number_integer()) return std::to_string(it->get<int64_t>());
  if (it->is_string()) return it->get<std::string>();
  return {};
}
const json* obj(const json& j, const char* k) {
  if (!j.is_object()) return nullptr;
  auto it = j.find(k);
  return it != j.end() && it->is_object() ? &*it : nullptr;
}
const json* arr(const json& j, const char* k) {
  if (!j.is_object()) return nullptr;
  auto it = j.find(k);
  return it != j.end() && it->is_array() ? &*it : nullptr;
}

int yearOf(const std::string& iso) {
  if (iso.size() < 4) return 0;
  int y = 0;
  for (int i = 0; i < 4; ++i) {
    if (iso[i] < '0' || iso[i] > '9') return 0;
    y = y * 10 + (iso[i] - '0');
  }
  return y;
}

ImageRef tmdbRef(ImageKind kind, const std::string& path) {
  if (path.empty()) return {};
  return {"tmdb", kind, path, 0};
}

// Download progress from Seerr's downloadStatus list (Radarr or Sonarr
// queue entries): bytes done over bytes in total. -1 if there is none.
float progressOf(const json& media) {
  const json* list = arr(media, "downloadStatus");
  if (!list || list->empty()) return -1;
  double size = 0, left = 0;
  for (auto& d : *list) {
    size += num(d, "size");
    left += num(d, "sizeLeft");
  }
  if (size <= 0) return 0;
  return float(std::clamp(1.0 - left / size, 0.0, 1.0));
}

// The newest request on a title (highest id), or null.
const json* newestRequest(const json& media) {
  const json* list = arr(media, "requests");
  if (!list) return nullptr;
  const json* best = nullptr;
  double bestId = -1;
  for (auto& r : *list)
    if (r.is_object() && num(r, "id", -1) > bestId) {
      bestId = num(r, "id", -1);
      best = &r;
    }
  return best;
}

RequestStatus fromRequestState(int rs) {
  switch (rs) {
    case kRequestPending: return RequestStatus::Pending;
    case kRequestApproved: return RequestStatus::Approved;
    case kRequestDeclined: return RequestStatus::Declined;
    case kRequestFailed: return RequestStatus::Failed;
    case kRequestCompleted: return RequestStatus::Available;
  }
  return RequestStatus::None;
}

// Media status alone, for a season or a title. Unknown and deleted say
// nothing; the caller looks at requests.
RequestStatus fromMediaStatus(int ms, bool downloading) {
  switch (ms) {
    case kPending: return RequestStatus::Pending;
    case kProcessing: return downloading ? RequestStatus::Downloading : RequestStatus::Approved;
    case kPartlyAvailable: return RequestStatus::Partial;
    case kAvailable: return RequestStatus::Available;
    case kBlocklisted: return RequestStatus::Declined;
  }
  return RequestStatus::None;
}

std::vector<std::string> genreNames(const json& j) {
  std::vector<std::string> out;
  if (const json* g = arr(j, "genres"))
    for (auto& x : *g)
      if (auto n = str(x, "name"); !n.empty()) out.push_back(n);
  return out;
}

std::vector<Person> castOf(const json& j) {
  std::vector<Person> out;
  const json* credits = obj(j, "credits");
  const json* cast = credits ? arr(*credits, "cast") : nullptr;
  if (!cast) return out;
  for (auto& c : *cast) {
    if (out.size() >= 30) break;
    Person p;
    p.id = "tmdbp:" + idText(c, "id");
    p.name = str(c, "name");
    p.role = str(c, "character");
    p.type = "Actor";
    p.image = tmdbRef(ImageKind::Thumb, str(c, "profilePath"));
    out.push_back(std::move(p));
  }
  return out;
}

// Directors, writers and producers from credits.crew, in that order, as
// Jellyfin names their types.
std::vector<Person> crewOf(const json& j) {
  std::vector<Person> out;
  const json* credits = obj(j, "credits");
  const json* crew = credits ? arr(*credits, "crew") : nullptr;
  if (!crew) return out;
  for (const char* type : {"Director", "Writer", "Producer"}) {
    int n = 0;
    for (auto& c : *crew) {
      std::string job = str(c, "job"), dept = str(c, "department");
      bool match = type == std::string("Director")   ? job == "Director"
                   : type == std::string("Writer")   ? dept == "Writing"
                                                      : job == "Producer";
      if (!match || n >= 4) continue;
      std::string id = "tmdbp:" + idText(c, "id");
      bool dup = false;
      for (auto& p : out) dup |= p.id == id && p.type == type;
      if (dup) continue;
      Person p;
      p.id = id;
      p.name = str(c, "name");
      p.role = job;
      p.type = type;
      p.image = tmdbRef(ImageKind::Thumb, str(c, "profilePath"));
      out.push_back(std::move(p));
      ++n;
    }
  }
  return out;
}

std::vector<std::string> namesOf(const json& j, const char* key) {
  std::vector<std::string> out;
  if (const json* list = arr(j, key))
    for (auto& x : *list)
      if (auto n = str(x, "name"); !n.empty()) out.push_back(n);
  return out;
}

// Theatrical, digital and physical release dates: the US ones, else the
// earliest of each kind anywhere.
std::vector<ReleaseDate> releasesOf(const json& j) {
  std::vector<ReleaseDate> out;
  const json* rel = obj(j, "releases");
  const json* list = rel ? arr(*rel, "results") : nullptr;
  if (!list) return out;
  static const std::pair<int, const char*> kinds[] = {{3, "Theatrical"}, {4, "Digital"}, {5, "Physical"}};
  for (auto& [type, name] : kinds) {
    std::string us, any;
    for (auto& r : *list) {
      const json* dates = arr(r, "release_dates");
      if (!dates) continue;
      for (auto& d : *dates) {
        if (int(num(d, "type")) != type) continue;
        std::string date = str(d, "release_date").substr(0, 10);
        if (date.size() < 10) continue;
        if (str(r, "iso_3166_1") == "US" && (us.empty() || date < us)) us = date;
        if (any.empty() || date < any) any = date;
      }
    }
    std::string date = us.empty() ? any : us;
    if (!date.empty()) out.push_back({name, date});
  }
  return out;
}

// US rating first, else the first one given.
std::string movieRating(const json& j) {
  const json* rel = obj(j, "releases");
  const json* list = rel ? arr(*rel, "results") : nullptr;
  if (!list) return {};
  std::string any;
  for (auto& r : *list) {
    const json* dates = arr(r, "release_dates");
    if (!dates) continue;
    for (auto& d : *dates) {
      std::string c = str(d, "certification");
      if (c.empty()) continue;
      if (str(r, "iso_3166_1") == "US") return c;
      if (any.empty()) any = c;
    }
  }
  return any;
}

std::string tvRating(const json& j) {
  const json* cr = obj(j, "contentRatings");
  const json* list = cr ? arr(*cr, "results") : nullptr;
  if (!list) return {};
  std::string any;
  for (auto& r : *list) {
    std::string c = str(r, "rating");
    if (c.empty()) continue;
    if (str(r, "iso_3166_1") == "US") return c;
    if (any.empty()) any = c;
  }
  return any;
}

// Per season: media season status first, then what requests ask for.
std::vector<SeasonState> seasonStates(const json& tv, const json* media) {
  std::vector<SeasonState> out;
  const json* list = arr(tv, "seasons");
  if (!list) return out;
  for (auto& s : *list) {
    int n = int(num(s, "seasonNumber", -1));
    if (n <= 0) continue;  // specials stay out
    SeasonState st;
    st.number = n;
    st.name = str(s, "name");
    if (st.name.empty()) st.name = "Season " + std::to_string(n);
    st.episodes = int(num(s, "episodeCount"));
    out.push_back(st);
  }
  if (!media || !media->is_object()) return out;
  bool downloading = progressOf(*media) >= 0;
  if (const json* ms = arr(*media, "seasons"))
    for (auto& m : *ms)
      for (auto& st : out)
        if (int(num(m, "seasonNumber", -1)) == st.number) st.status = fromMediaStatus(int(num(m, "status")), downloading);
  if (const json* reqs = arr(*media, "requests"))
    for (auto& r : *reqs) {
      int rs = int(num(r, "status"));
      if (rs != kRequestPending && rs != kRequestApproved) continue;
      if (const json* rss = arr(r, "seasons"))
        for (auto& x : *rss)
          for (auto& st : out)
            if (int(num(x, "seasonNumber", -1)) == st.number && st.status == RequestStatus::None)
              st.status = rs == kRequestPending ? RequestStatus::Pending : RequestStatus::Approved;
    }
  return out;
}

}  // namespace

RequestInfo parseMediaInfo(const json& m) {
  RequestInfo info;
  if (!m.is_object()) return info;
  info.libraryId = str(m, "jellyfinMediaId");
  info.progress = progressOf(m);
  bool downloading = info.progress >= 0;
  int ms = int(num(m, "status", kUnknown));
  const json* req = newestRequest(m);
  int rs = req ? int(num(*req, "status")) : 0;
  RequestStatus s = fromMediaStatus(ms, downloading);
  if (ms == kProcessing && rs == kRequestFailed) s = RequestStatus::Failed;
  if (s == RequestStatus::None) {
    // Unknown or deleted: the newest request says where it stands. A
    // completed request on deleted media asks nothing now.
    s = fromRequestState(rs);
    if (s == RequestStatus::Available) s = RequestStatus::None;
  }
  info.status = s;
  if (s != RequestStatus::Downloading && s != RequestStatus::Partial) info.progress = -1;
  return info;
}

RequestInfo parseRequestState(const json& r) {
  RequestInfo info;
  if (!r.is_object()) return info;
  int rs = int(num(r, "status"));
  const json* media = obj(r, "media");
  int ms = media ? int(num(*media, "status", kUnknown)) : kUnknown;
  float progress = media ? progressOf(*media) : -1;
  if (media) info.libraryId = str(*media, "jellyfinMediaId");
  RequestStatus s;
  if (rs == kRequestDeclined)
    s = RequestStatus::Declined;
  else if (rs == kRequestFailed)
    s = RequestStatus::Failed;
  else if (ms == kAvailable || ms == kPartlyAvailable || ms == kProcessing)
    s = fromMediaStatus(ms, progress >= 0);
  else
    s = fromRequestState(rs);
  info.status = s;
  info.progress = (s == RequestStatus::Downloading || s == RequestStatus::Partial) ? progress : -1;
  std::string created = str(r, "createdAt");
  if (!created.empty()) info.requested = parseIsoMs(created) / 1000;
  return info;
}

Item parseResult(const json& r) {
  Item it;
  std::string type = str(r, "mediaType");
  if (type != "movie" && type != "tv") return it;
  it.kind = type == "movie" ? ItemKind::Movie : ItemKind::Series;
  it.tmdbId = idText(r, "id");
  it.id = requestItemId(it.kind, it.tmdbId);
  it.name = str(r, type == "movie" ? "title" : "name");
  it.premiereDate = str(r, type == "movie" ? "releaseDate" : "firstAirDate");
  it.year = yearOf(it.premiereDate);
  it.overview = str(r, "overview");
  it.communityRating = num(r, "voteAverage");
  it.primary = tmdbRef(ImageKind::Primary, str(r, "posterPath"));
  it.backdrop = tmdbRef(ImageKind::Backdrop, str(r, "backdropPath"));
  it.primaryAspect = 2.f / 3.f;
  if (const json* m = obj(r, "mediaInfo")) {
    it.request = parseMediaInfo(*m);
    it.tvdbId = idText(*m, "tvdbId");
  }
  return it;
}

std::vector<Item> parseResults(const json& page) {
  std::vector<Item> out;
  const json* list = page.is_array() ? &page : arr(page, "results");
  if (!list) return out;
  for (auto& r : *list) {
    Item it = parseResult(r);
    if (it.kind != ItemKind::Other && !it.tmdbId.empty()) out.push_back(std::move(it));
  }
  return out;
}

Item parseMovie(const json& j) {
  Item it;
  if (!j.is_object()) return it;
  it.kind = ItemKind::Movie;
  it.tmdbId = idText(j, "id");
  it.id = requestItemId(it.kind, it.tmdbId);
  it.name = str(j, "title");
  it.originalTitle = str(j, "originalTitle");
  it.overview = str(j, "overview");
  it.tagline = str(j, "tagline");
  it.premiereDate = str(j, "releaseDate");
  it.year = yearOf(it.premiereDate);
  it.runtime = num(j, "runtime") * 60;
  it.communityRating = num(j, "voteAverage");
  it.officialRating = movieRating(j);
  it.genres = genreNames(j);
  it.people = castOf(j);
  for (Person& p : crewOf(j)) it.people.push_back(std::move(p));
  it.primary = tmdbRef(ImageKind::Primary, str(j, "posterPath"));
  it.backdrop = tmdbRef(ImageKind::Backdrop, str(j, "backdropPath"));
  it.primaryAspect = 2.f / 3.f;
  if (const json* m = obj(j, "mediaInfo")) it.request = parseMediaInfo(*m);
  Details& d = it.details;
  d.budget = int64_t(num(j, "budget"));
  d.revenue = int64_t(num(j, "revenue"));
  d.originalLanguage = str(j, "originalLanguage");
  d.studios = namesOf(j, "productionCompanies");
  d.releases = releasesOf(j);
  d.imdbId = str(j, "imdbId");
  if (const json* ext = obj(j, "externalIds"); ext && d.imdbId.empty()) d.imdbId = str(*ext, "imdbId");
  if (const json* c = obj(j, "collection")) d.collectionTmdbId = idText(*c, "id");
  return it;
}

Item parseTv(const json& j) {
  Item it;
  if (!j.is_object()) return it;
  it.kind = ItemKind::Series;
  it.tmdbId = idText(j, "id");
  it.id = requestItemId(it.kind, it.tmdbId);
  it.name = str(j, "name");
  it.originalTitle = str(j, "originalName");
  it.overview = str(j, "overview");
  it.tagline = str(j, "tagline");
  it.premiereDate = str(j, "firstAirDate");
  it.endDate = str(j, "lastAirDate");
  it.year = yearOf(it.premiereDate);
  std::string st = str(j, "status");
  it.status = st == "Ended" || st == "Canceled" ? "Ended" : "Continuing";
  it.communityRating = num(j, "voteAverage");
  it.officialRating = tvRating(j);
  it.genres = genreNames(j);
  it.people = castOf(j);
  // The creators stand in the writers' place, as Jellyfin lists them.
  if (const json* created = arr(j, "createdBy"))
    for (auto& c : *created) {
      Person p;
      p.id = "tmdbp:" + idText(c, "id");
      p.name = str(c, "name");
      p.role = "Creator";
      p.type = "Writer";
      p.image = tmdbRef(ImageKind::Thumb, str(c, "profilePath"));
      if (!p.name.empty()) it.people.push_back(std::move(p));
    }
  for (Person& p : crewOf(j)) it.people.push_back(std::move(p));
  it.primary = tmdbRef(ImageKind::Primary, str(j, "posterPath"));
  it.backdrop = tmdbRef(ImageKind::Backdrop, str(j, "backdropPath"));
  it.primaryAspect = 2.f / 3.f;
  Details& d = it.details;
  d.originalLanguage = str(j, "originalLanguage");
  d.studios = namesOf(j, "networks");
  for (auto& c : namesOf(j, "productionCompanies"))
    if (std::find(d.studios.begin(), d.studios.end(), c) == d.studios.end()) d.studios.push_back(c);
  d.episodeCount = int(num(j, "numberOfEpisodes"));
  if (const json* next = obj(j, "nextEpisodeToAir")) {
    d.nextAirDate = str(*next, "airDate");
    d.nextSeason = int(num(*next, "seasonNumber", -1));
    d.nextEpisode = int(num(*next, "episodeNumber", -1));
  }
  if (const json* ext = obj(j, "externalIds")) {
    it.tvdbId = idText(*ext, "tvdbId");
    d.imdbId = str(*ext, "imdbId");
  }
  const json* m = obj(j, "mediaInfo");
  if (m) {
    it.request = parseMediaInfo(*m);
    if (it.tvdbId.empty()) it.tvdbId = idText(*m, "tvdbId");
  }
  it.request.seasons = seasonStates(j, m);
  it.childCount = int(it.request.seasons.size());
  return it;
}

std::vector<Item> parseSeasonItems(const json& tv) {
  std::vector<Item> out;
  const json* list = arr(tv, "seasons");
  if (!list) return out;
  Item show = parseTv(tv);
  for (auto& s : *list) {
    int n = int(num(s, "seasonNumber", -1));
    if (n <= 0) continue;
    Item it;
    it.kind = ItemKind::Season;
    it.id = show.id + ":s" + std::to_string(n);
    it.seriesId = show.id;
    it.seriesName = show.name;
    it.name = str(s, "name");
    if (it.name.empty()) it.name = "Season " + std::to_string(n);
    it.index = n;
    it.childCount = int(num(s, "episodeCount"));
    it.overview = str(s, "overview");
    it.primary = tmdbRef(ImageKind::Primary, str(s, "posterPath"));
    if (!it.primary.valid()) it.primary = show.primary;
    for (auto& st : show.request.seasons)
      if (st.number == n) it.request.status = st.status;
    out.push_back(std::move(it));
  }
  return out;
}

std::vector<Item> parseEpisodes(const json& season, const std::string& tvId) {
  std::vector<Item> out;
  const json* list = arr(season, "episodes");
  if (!list) return out;
  std::string seriesId = "tmdb:tv:" + tvId;
  for (auto& e : *list) {
    Item it;
    it.kind = ItemKind::Episode;
    it.id = seriesId + ":e" + idText(e, "id");
    it.seriesId = seriesId;
    it.name = str(e, "name");
    it.overview = str(e, "overview");
    it.index = int(num(e, "episodeNumber", -1));
    it.parentIndex = int(num(e, "seasonNumber", -1));
    it.premiereDate = str(e, "airDate");
    it.year = yearOf(it.premiereDate);
    it.primary = tmdbRef(ImageKind::Thumb, str(e, "stillPath"));
    out.push_back(std::move(it));
  }
  return out;
}

std::vector<Item> parseRequests(const json& page) {
  std::vector<Item> out;
  const json* list = arr(page, "results");
  if (!list) return out;
  for (auto& r : *list) {
    const json* media = obj(r, "media");
    if (!media) continue;
    Item it;
    it.kind = str(r, "type") == "tv" ? ItemKind::Series : ItemKind::Movie;
    it.tmdbId = idText(*media, "tmdbId");
    if (it.tmdbId.empty()) continue;
    it.tvdbId = idText(*media, "tvdbId");
    it.id = requestItemId(it.kind, it.tmdbId);
    it.request = parseRequestState(r);
    out.push_back(std::move(it));
  }
  return out;
}

Ratings parseMovieRatings(const json& j) {
  Ratings r;
  if (const json* rt = obj(j, "rt")) {
    r.critics = int(num(*rt, "criticsScore", -1));
    r.audience = int(num(*rt, "audienceScore", -1));
    r.criticsFresh = str(*rt, "criticsRating") != "Rotten";
    r.audienceUpright = str(*rt, "audienceRating") != "Spilled";
  }
  if (const json* imdb = obj(j, "imdb")) r.imdb = num(*imdb, "criticsScore");
  return r;
}

Ratings parseTvRatings(const json& j) {
  Ratings r;
  if (!j.is_object()) return r;
  r.critics = int(num(j, "criticsScore", -1));
  r.audience = int(num(j, "audienceScore", -1));
  r.criticsFresh = str(j, "criticsRating") != "Rotten";
  r.audienceUpright = str(j, "audienceRating") != "Spilled";
  return r;
}

Item parsePerson(const json& j) {
  Item it;
  if (!j.is_object()) return it;
  it.kind = ItemKind::Person;
  it.tmdbId = idText(j, "id");
  it.id = "tmdbp:" + it.tmdbId;
  it.name = str(j, "name");
  it.overview = str(j, "biography");
  it.premiereDate = str(j, "birthday");
  it.endDate = str(j, "deathday");
  it.year = yearOf(it.premiereDate);
  it.primary = tmdbRef(ImageKind::Thumb, str(j, "profilePath"));
  it.primaryAspect = 2.f / 3.f;
  it.details.birthPlace = str(j, "placeOfBirth");
  it.details.department = str(j, "knownForDepartment");
  it.details.imdbId = str(j, "imdbId");
  return it;
}

std::vector<Item> parseCredits(const json& j) {
  std::vector<Item> out;
  auto add = [&](const json* list, bool cast) {
    if (!list) return;
    for (auto& c : *list) {
      Item it = parseResult(c);
      if (it.kind == ItemKind::Other || it.tmdbId.empty()) continue;
      std::string part = cast ? str(c, "character") : str(c, "job");
      Item* same = nullptr;
      for (Item& o : out)
        if (o.id == it.id) same = &o;
      if (same) {
        if (!part.empty() && same->details.credit.find(part) == std::string::npos)
          same->details.credit += (same->details.credit.empty() ? "" : ", ") + part;
        continue;
      }
      // Talk shows and award nights list everyone; leave out what has
      // neither a poster nor a date.
      if (!it.primary.valid() && it.premiereDate.empty()) continue;
      it.details.credit = part;
      out.push_back(std::move(it));
    }
  };
  add(arr(j, "cast"), true);
  add(arr(j, "crew"), false);
  // Newest first; titles with no date yet (announced) lead.
  std::stable_sort(out.begin(), out.end(), [](const Item& a, const Item& b) {
    if (a.premiereDate.empty() != b.premiereDate.empty()) return a.premiereDate.empty();
    return a.premiereDate > b.premiereDate;
  });
  return out;
}

RequestAccess parseAccess(const json& user, const json& quota) {
  RequestAccess a;
  unsigned perms = unsigned(num(user, "permissions"));
  bool admin = perms & kAdmin;
  a.movies = admin || (perms & (kRequest | kRequestMovie));
  a.shows = admin || (perms & (kRequest | kRequestTv));
  auto read = [](const json* q, int& left, int& limit, int& days) {
    if (!q) return;
    limit = int(num(*q, "limit"));
    days = int(num(*q, "days"));
    if (limit > 0) left = std::max(0, int(num(*q, "remaining", limit)));
    if (q->value("restricted", false)) left = 0;
  };
  read(obj(quota, "movie"), a.moviesLeft, a.movieLimit, a.movieDays);
  read(obj(quota, "tv"), a.showsLeft, a.showLimit, a.showDays);
  return a;
}

RequestOutcome parseRequestAnswer(int status, const std::string& body) {
  RequestOutcome o;
  json j = json::parse(body, nullptr, false);
  o.message = str(j, "message");
  if (o.message.empty()) o.message = str(j, "error");
  using K = RequestOutcome::Kind;
  if (status == 200 || status == 201) {
    o.kind = K::Ok;
    o.info = parseRequestState(j);
    return o;
  }
  if (status == 202) {
    o.kind = K::Nothing;
  } else if (status == 409) {
    o.kind = K::Exists;
  } else if (status == 401) {
    o.kind = K::SignedOut;
  } else if (status == 403) {
    // One status for several reasons; the message tells them apart.
    std::string m = o.message;
    std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (m.find("quota") != std::string::npos)
      o.kind = K::Quota;
    else if (m.find("blocklist") != std::string::npos)
      o.kind = K::Blocked;
    else if (m.find("access this endpoint") != std::string::npos)
      o.kind = K::SignedOut;
    else
      o.kind = K::NoPermission;
  } else {
    o.kind = K::Failed;
  }
  return o;
}

std::vector<SearchResult> mergeSearch(const std::vector<SearchResult>& library, const std::vector<Item>& seerr) {
  std::vector<SearchResult> out = library;
  for (const Item& s : seerr) {
    if (s.kind != ItemKind::Movie && s.kind != ItemKind::Series) continue;
    bool dup = false;
    for (const SearchResult& l : library) {
      const Item& li = l.item;
      if (li.kind != s.kind) continue;
      if ((!li.tmdbId.empty() && li.tmdbId == s.tmdbId) || (!li.tvdbId.empty() && li.tvdbId == s.tvdbId) ||
          (!s.request.libraryId.empty() && li.id == s.request.libraryId)) {
        dup = true;
        break;
      }
    }
    if (!dup) out.push_back({SearchResult::Source::Request, s});
  }
  return out;
}

std::string tmdbSize(ImageKind kind, int width) {
  static const int posters[] = {92, 154, 185, 342, 500, 780};
  static const int backdrops[] = {300, 780, 1280};
  static const int thumbs[] = {185, 300};  // profiles and stills
  auto pick = [width](const int* sizes, int n) {
    for (int i = 0; i < n; ++i)
      if (sizes[i] >= width) return "w" + std::to_string(sizes[i]);
    return std::string("original");
  };
  switch (kind) {
    case ImageKind::Backdrop: return pick(backdrops, 3);
    case ImageKind::Thumb: return pick(thumbs, 2);
    default: return pick(posters, 6);
  }
}

std::string sessionCookie(const std::vector<std::string>& setCookies) {
  for (const std::string& c : setCookies) {
    if (c.rfind("connect.sid=", 0) != 0) continue;
    size_t end = c.find(';');
    return c.substr(0, end);
  }
  return {};
}

const char* statusWord(RequestStatus s) {
  switch (s) {
    case RequestStatus::None: return "";
    case RequestStatus::Pending: return "Pending";
    case RequestStatus::Approved: return "Approved";
    case RequestStatus::Downloading: return "Downloading";
    case RequestStatus::Partial: return "Partly available";
    case RequestStatus::Available: return "Available";
    case RequestStatus::Declined: return "Declined";
    case RequestStatus::Failed: return "Failed";
  }
  return "";
}

}  // namespace mt::media::seerr
