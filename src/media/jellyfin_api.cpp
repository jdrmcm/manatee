#include "media/jellyfin_api.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "media/tracks.h"
#include "net/http.h"

namespace mt::media::jf {

using nlohmann::json;

const char* kListFields = "PrimaryImageAspectRatio,Overview,Genres,ChildCount,DateCreated,ProviderIds";
const char* kDetailFields =
    "PrimaryImageAspectRatio,Overview,Genres,People,ChildCount,Taglines,MediaSources,MediaStreams,Trickplay,"
    "DateCreated,ProviderIds,OriginalTitle,Chapters,Studios,Tags,RecursiveItemCount,ProductionLocations,"
    "LocalTrailerCount,SpecialFeatureCount";

namespace {

std::string str(const json& j, const char* k) {
  auto it = j.find(k);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}
double num(const json& j, const char* k, double def = 0) {
  auto it = j.find(k);
  return it != j.end() && it->is_number() ? it->get<double>() : def;
}
int64_t int64(const json& j, const char* k, int64_t def = 0) {
  auto it = j.find(k);
  return it != j.end() && it->is_number() ? it->get<int64_t>() : def;
}
bool flag(const json& j, const char* k) {
  auto it = j.find(k);
  return it != j.end() && it->is_boolean() && it->get<bool>();
}
const json* obj(const json& j, const char* k) {
  auto it = j.find(k);
  return it != j.end() && it->is_object() ? &*it : nullptr;
}
const json* arr(const json& j, const char* k) {
  auto it = j.find(k);
  return it != j.end() && it->is_array() ? &*it : nullptr;
}

ItemKind kindOf(const std::string& t) {
  if (t == "Movie") return ItemKind::Movie;
  if (t == "Series") return ItemKind::Series;
  if (t == "Season") return ItemKind::Season;
  if (t == "Episode") return ItemKind::Episode;
  if (t == "CollectionFolder" || t == "UserView") return ItemKind::Library;
  // Songs only come from a remote control (no music library is listed);
  // the player takes them like a video.
  // Trailers and other extras play like any video.
  if (t == "Video" || t == "MusicVideo" || t == "Audio" || t == "Trailer") return ItemKind::Video;
  if (t == "Person") return ItemKind::Person;
  return ItemKind::Other;
}

ImageRef ref(const std::string& id, ImageKind kind, const std::string& tag) {
  if (id.empty() || tag.empty()) return {};
  return {id, kind, tag, 0};
}

std::string firstTag(const json& j, const char* k) {
  if (const json* a = arr(j, k); a && !a->empty() && (*a)[0].is_string()) return (*a)[0].get<std::string>();
  return {};
}

int yearOf(const std::string& isoDate) {
  if (isoDate.size() >= 4) {
    int y = 0;
    for (int i = 0; i < 4; ++i) {
      if (isoDate[i] < '0' || isoDate[i] > '9') return 0;
      y = y * 10 + (isoDate[i] - '0');
    }
    return y;
  }
  return 0;
}

}  // namespace

UserState parseUserData(const json& u) {
  UserState s;
  s.played = flag(u, "Played");
  s.position = ticksToSeconds(int64(u, "PlaybackPositionTicks"));
  s.playedPercent = num(u, "PlayedPercentage");
  s.unplayedCount = int(int64(u, "UnplayedItemCount", -1));
  s.favorite = flag(u, "IsFavorite");
  return s;
}

TrickplayInfo parseTrickplay(const json& item, const std::string& mediaSourceId) {
  TrickplayInfo t;
  const json* tp = obj(item, "Trickplay");
  if (!tp) return t;
  const json* src = nullptr;
  if (auto it = tp->find(mediaSourceId); it != tp->end() && it->is_object())
    src = &*it;
  else if (!tp->empty() && tp->begin()->is_object())
    src = &*tp->begin();
  if (!src) return t;
  // Several widths may exist; take the one closest to 320 px.
  const json* best = nullptr;
  int bestScore = 1 << 30;
  for (auto& [w, info] : src->items()) {
    if (!info.is_object()) continue;
    int width = int(int64(info, "Width"));
    int score = std::abs(width - 320);
    if (score < bestScore) {
      bestScore = score;
      best = &info;
    }
  }
  if (!best) return t;
  t.mediaSourceId = tp->find(mediaSourceId) != tp->end() ? mediaSourceId : tp->begin().key();
  t.width = int(int64(*best, "Width"));
  t.height = int(int64(*best, "Height"));
  t.tileColumns = int(int64(*best, "TileWidth"));
  t.tileRows = int(int64(*best, "TileHeight"));
  t.count = int(int64(*best, "ThumbnailCount"));
  t.interval = num(*best, "Interval") / 1000.0;
  return t;
}

Item parseItem(const json& j) {
  Item it;
  if (!j.is_object()) return it;
  it.id = str(j, "Id");
  it.kind = kindOf(str(j, "Type"));
  it.name = str(j, "Name");
  it.overview = str(j, "Overview");
  it.originalTitle = str(j, "OriginalTitle");
  if (const json* tl = arr(j, "Taglines"); tl && !tl->empty() && (*tl)[0].is_string())
    it.tagline = (*tl)[0].get<std::string>();
  it.officialRating = str(j, "OfficialRating");
  it.communityRating = num(j, "CommunityRating");
  it.criticRating = num(j, "CriticRating");
  it.premiereDate = str(j, "PremiereDate");
  it.endDate = str(j, "EndDate");
  it.status = str(j, "Status");
  it.year = int(int64(j, "ProductionYear"));
  if (!it.year) it.year = yearOf(it.premiereDate);
  it.runtime = ticksToSeconds(int64(j, "RunTimeTicks"));
  if (const json* g = arr(j, "Genres"))
    for (auto& v : *g)
      if (v.is_string()) it.genres.push_back(v.get<std::string>());
  if (const json* ppl = arr(j, "People")) {
    for (auto& p : *ppl) {
      Person person;
      person.id = str(p, "Id");
      person.name = str(p, "Name");
      person.role = str(p, "Role");
      person.type = str(p, "Type");
      person.image = ref(person.id, ImageKind::Primary, str(p, "PrimaryImageTag"));
      it.people.push_back(std::move(person));
    }
  }
  it.seriesId = str(j, "SeriesId");
  it.seriesName = str(j, "SeriesName");
  it.seasonId = str(j, "SeasonId");
  it.seasonName = str(j, "SeasonName");
  it.index = int(int64(j, "IndexNumber", -1));
  it.parentIndex = int(int64(j, "ParentIndexNumber", -1));

  if (const json* tags = obj(j, "ImageTags")) {
    it.primary = ref(it.id, ImageKind::Primary, str(*tags, "Primary"));
    it.thumb = ref(it.id, ImageKind::Thumb, str(*tags, "Thumb"));
    it.logo = ref(it.id, ImageKind::Logo, str(*tags, "Logo"));
  }
  it.backdrop = ref(it.id, ImageKind::Backdrop, firstTag(j, "BackdropImageTags"));
  if (!it.backdrop.valid())
    it.backdrop = ref(str(j, "ParentBackdropItemId"), ImageKind::Backdrop, firstTag(j, "ParentBackdropImageTags"));
  if (!it.thumb.valid()) it.thumb = ref(str(j, "ParentThumbItemId"), ImageKind::Thumb, str(j, "ParentThumbImageTag"));
  if (!it.logo.valid()) it.logo = ref(str(j, "ParentLogoItemId"), ImageKind::Logo, str(j, "ParentLogoImageTag"));
  it.seriesPrimary = ref(it.seriesId, ImageKind::Primary, str(j, "SeriesPrimaryImageTag"));
  if (it.kind == ItemKind::Season && !it.primary.valid()) it.primary = it.seriesPrimary;
  it.primaryAspect = float(num(j, "PrimaryImageAspectRatio"));

  if (const json* u = obj(j, "UserData")) it.user = parseUserData(*u);
  it.childCount = int(int64(j, "ChildCount"));
  it.collectionType = str(j, "CollectionType");

  if (const json* ms = arr(j, "MediaSources")) {
    for (auto& s : *ms) {
      MediaSource src;
      src.id = str(s, "Id");
      src.container = str(s, "Container");
      // The server may run on Windows. Without a path, the name is the file's
      // or a version's.
      src.fileName = str(s, "Path");
      if (size_t at = src.fileName.find_last_of("/\\"); at != std::string::npos) src.fileName.erase(0, at + 1);
      if (src.fileName.empty()) src.fileName = str(s, "Name");
      src.size = int64(s, "Size");
      src.bitrate = int64(s, "Bitrate");
      src.directPlay = flag(s, "SupportsDirectPlay") || flag(s, "SupportsDirectStream");
      if (const json* st = arr(s, "MediaStreams")) {
        for (auto& x : *st) {
          MediaStream m;
          m.index = int(int64(x, "Index", -1));
          m.type = str(x, "Type");
          m.codec = str(x, "Codec");
          m.language = str(x, "Language");
          m.title = str(x, "Title");
          m.videoRange = str(x, "VideoRange");
          m.videoRangeType = str(x, "VideoRangeType");
          m.profile = str(x, "Profile");
          m.channelLayout = str(x, "ChannelLayout");
          m.external = flag(x, "IsExternal");
          m.isDefault = flag(x, "IsDefault");
          m.forced = flag(x, "IsForced");
          m.width = int(int64(x, "Width"));
          m.height = int(int64(x, "Height"));
          m.channels = int(int64(x, "Channels"));
          m.bitDepth = int(int64(x, "BitDepth"));
          src.streams.push_back(std::move(m));
        }
      }
      it.sources.push_back(std::move(src));
    }
  }
  it.trickplay = parseTrickplay(j, it.sources.empty() ? it.id : it.sources[0].id);
  if (const json* ids = obj(j, "ProviderIds")) {
    // Keys are "Tmdb", "Tvdb"; some servers send other cases.
    for (auto& [k, v] : ids->items()) {
      if (!v.is_string()) continue;
      std::string key = k;
      for (char& c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
      if (key == "tmdb") it.tmdbId = v.get<std::string>();
      if (key == "tvdb") it.tvdbId = v.get<std::string>();
      if (key == "imdb") it.details.imdbId = v.get<std::string>();
      if (key == "tmdbcollection") it.details.collectionTmdbId = v.get<std::string>();
    }
  }
  Details& d = it.details;
  if (const json* st = arr(j, "Studios"))
    for (auto& x : *st)
      if (auto n = str(x, "Name"); !n.empty()) d.studios.push_back(n);
  if (const json* tags = arr(j, "Tags"))
    for (auto& x : *tags)
      if (x.is_string()) d.tags.push_back(x.get<std::string>());
  if (const json* ch = arr(j, "Chapters")) {
    int n = 0;
    for (auto& x : *ch) {
      Chapter c;
      c.start = ticksToSeconds(int64(x, "StartPositionTicks"));
      c.name = str(x, "Name");
      if (std::string tag = str(x, "ImageTag"); !tag.empty()) c.image = {it.id, ImageKind::Chapter, tag, n};
      d.chapters.push_back(std::move(c));
      ++n;
    }
  }
  if (const json* pl = arr(j, "ProductionLocations"); pl && !pl->empty() && (*pl)[0].is_string())
    d.birthPlace = (*pl)[0].get<std::string>();
  if (it.kind == ItemKind::Series) d.episodeCount = int(int64(j, "RecursiveItemCount"));
  d.trailerCount = int(int64(j, "LocalTrailerCount", -1));
  d.extraCount = int(int64(j, "SpecialFeatureCount", -1));
  d.extraType = str(j, "ExtraType");
  return it;
}

std::vector<Item> parseItems(const json& j) {
  std::vector<Item> out;
  const json* list = j.is_array() ? &j : arr(j, "Items");
  if (!list) return out;
  out.reserve(list->size());
  for (auto& x : *list) out.push_back(parseItem(x));
  return out;
}

ItemPage parsePage(const json& j, int start) {
  ItemPage p;
  p.items = parseItems(j);
  p.start = int(int64(j, "StartIndex", start));
  p.total = int(int64(j, "TotalRecordCount", int64_t(p.start + p.items.size())));
  return p;
}

std::vector<std::string> parseNames(const json& j) {
  std::vector<std::string> out;
  const json* list = j.is_array() ? &j : arr(j, "Items");
  if (!list) return out;
  for (auto& x : *list)
    if (auto n = str(x, "Name"); !n.empty()) out.push_back(n);
  return out;
}

std::string libraryPath(const LibraryQuery& q, const std::string& userId) {
  std::string types = q.collectionType == "movies"    ? "Movie"
                      : q.collectionType == "tvshows" ? "Series"
                                                      : "Movie,Series,Video";
  const char* sort = "SortName";
  switch (q.sort) {
    case SortBy::Name: sort = "SortName"; break;
    case SortBy::Added: sort = "DateCreated,SortName"; break;
    case SortBy::Year: sort = "ProductionYear,PremiereDate,SortName"; break;
    case SortBy::Rating: sort = "CommunityRating,SortName"; break;
  }
  std::string p = "/Items?userId=" + userId + "&parentId=" + q.libraryId + "&recursive=true&includeItemTypes=" +
                  types + "&sortBy=" + sort + "&sortOrder=" + (q.descending ? "Descending" : "Ascending") +
                  "&startIndex=" + std::to_string(q.start) + "&limit=" + std::to_string(q.limit) +
                  "&fields=" + kListFields + "&enableTotalRecordCount=true&imageTypeLimit=1";
  if (!q.genre.empty()) p += "&genres=" + net::urlEncode(q.genre);
  if (q.decade > 0) {
    p += "&years=";
    for (int y = q.decade; y < q.decade + 10; ++y) p += (y == q.decade ? "" : "%2C") + std::to_string(y);
  }
  switch (q.watched) {
    case WatchFilter::All: break;
    case WatchFilter::Unwatched: p += "&filters=IsUnplayed"; break;
    case WatchFilter::Watched: p += "&filters=IsPlayed"; break;
    case WatchFilter::InProgress: p += "&filters=IsResumable"; break;
  }
  return p;
}

std::string deviceName() {
#if defined(__aarch64__)
  return "Manatee (Steam Frame)";
#else
  return "Manatee (Linux)";
#endif
}

void addPlayerReport(json& body, const PlayerReport& r) {
  if (!r.valid) return;
  body["VolumeLevel"] = r.volume;
  body["IsMuted"] = r.muted;
  if (r.audioStream >= 0) body["AudioStreamIndex"] = r.audioStream;
  body["SubtitleStreamIndex"] = r.subtitleStream;
  body["RepeatMode"] = "RepeatNone";
  body["PlaybackOrder"] = "Default";
  json q = json::array();
  for (auto& e : r.queue) q.push_back({{"Id", e.id}, {"PlaylistItemId", e.playlistItemId}});
  body["NowPlayingQueue"] = q;
  if (!r.playlistItemId.empty()) body["PlaylistItemId"] = r.playlistItemId;
}

std::string authHeader(const std::string& deviceName, const std::string& deviceId, const std::string& version,
                       const std::string& token) {
  std::string h = "Authorization: MediaBrowser Client=\"Manatee\", Device=\"" + deviceName + "\", DeviceId=\"" +
                  deviceId + "\", Version=\"" + version + "\"";
  if (!token.empty()) h += ", Token=\"" + token + "\"";
  return h;
}

std::string libraryKey(const Item& item) {
  bool child = item.kind == ItemKind::Episode || item.kind == ItemKind::Season;
  return child && !item.seriesId.empty() ? item.seriesId : item.id;
}

std::string ancestorsPath(const std::string& id, const std::string& userId) {
  return "/Items/" + id + "/Ancestors?userId=" + userId;
}

std::string parseLibraryId(const json& j) {
  if (!j.is_array()) return {};
  for (auto& a : j)
    if (a.is_object() && str(a, "Type") == "CollectionFolder") return str(a, "Id");
  return {};
}

std::string similarPath(const std::string& id, const std::string& userId) {
  return "/Items/" + id + "/Similar?userId=" + userId + "&limit=16&fields=" + kListFields;
}

std::string extrasPath(const std::string& id, const std::string& userId, bool trailers) {
  return "/Items/" + id + (trailers ? "/LocalTrailers" : "/SpecialFeatures") + "?userId=" + userId;
}

std::string boxSetsPath(const std::string& userId) {
  return "/Items?userId=" + userId +
         "&recursive=true&includeItemTypes=BoxSet&fields=ProviderIds&enableImages=false&enableUserData=false";
}

Item findBoxSet(const json& j, const std::string& collectionTmdbId) {
  if (collectionTmdbId.empty()) return {};
  for (const Item& b : parseItems(j))
    if (b.tmdbId == collectionTmdbId) return b;
  return {};
}

std::string boxSetItemsPath(const std::string& boxSetId, const std::string& userId) {
  return "/Items?userId=" + userId + "&parentId=" + boxSetId +
         "&sortBy=ProductionYear,PremiereDate,SortName&sortOrder=Ascending&fields=" + kListFields;
}

std::string personItemsPath(const std::string& personId, const std::string& userId) {
  return "/Items?userId=" + userId + "&personIds=" + personId +
         "&recursive=true&includeItemTypes=Movie,Series&sortBy=ProductionYear,PremiereDate,SortName"
         "&sortOrder=Descending&limit=100&fields=People," + kListFields;
}

std::string personSearchPath(const std::string& name, const std::string& userId) {
  return "/Persons?userId=" + userId + "&searchTerm=" + net::urlEncode(name) + "&limit=10";
}

std::vector<Item> parsePersonItems(const json& j, const std::string& personId) {
  std::vector<Item> out = parseItems(j);
  for (Item& it : out) {
    // Their part in it: the character, else the job.
    for (const Person& p : it.people)
      if (p.id == personId) {
        std::string part = p.type == "Actor" || p.type == "GuestStar" ? p.role : p.type;
        if (part.empty()) continue;
        if (it.details.credit.empty())
          it.details.credit = part;
        else if (it.details.credit.find(part) == std::string::npos)
          it.details.credit += ", " + part;
      }
    it.people.clear();  // only asked for to find the part; not kept
  }
  return out;
}

std::string languagesPath(const std::string& libraryId, const std::string& userId) {
  return "/Items?userId=" + userId + "&parentId=" + libraryId +
         "&recursive=true&includeItemTypes=Movie,Episode&sortBy=Random&limit=60&fields=MediaStreams"
         "&enableImages=false&enableUserData=false";
}

LibraryLanguages parseLanguages(const json& j) {
  std::map<std::string, int> audio, subs;
  const json* list = j.is_array() ? &j : arr(j, "Items");
  if (list)
    for (auto& it : *list) {
      if (!it.is_object()) continue;
      const json* streams = arr(it, "MediaStreams");
      if (!streams)
        if (const json* ms = arr(it, "MediaSources"); ms && !ms->empty()) streams = arr((*ms)[0], "MediaStreams");
      if (!streams) continue;
      std::set<std::string> a, s;  // count each language once per file
      for (auto& x : *streams) {
        std::string lang = normLang(str(x, "Language"));
        if (lang.empty()) continue;
        if (str(x, "Type") == "Audio") a.insert(lang);
        if (str(x, "Type") == "Subtitle") s.insert(lang);
      }
      for (auto& l : a) ++audio[l];
      for (auto& l : s) ++subs[l];
    }
  auto ordered = [](const std::map<std::string, int>& m) {
    std::vector<std::pair<std::string, int>> v(m.begin(), m.end());
    std::stable_sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.second > y.second; });
    std::vector<std::string> out;
    for (auto& [l, n] : v) out.push_back(l);
    return out;
  };
  return {ordered(audio), ordered(subs)};
}

}  // namespace mt::media::jf
