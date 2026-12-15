#include "media/model.h"

#include <cstdio>
#include <functional>

#include <nlohmann/json.hpp>

namespace mt::media {

using nlohmann::json;

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ImageRef, itemId, kind, tag, index)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(UserState, played, position, playedPercent, unplayedCount, favorite)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Person, id, name, role, type, image)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(MediaStream, index, type, codec, language, title, videoRange,
                                                external, isDefault, forced, width, height, channels, bitDepth,
                                                videoRangeType, profile, channelLayout)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(MediaSource, id, container, fileName, size, bitrate, directPlay, streams)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(TrickplayInfo, mediaSourceId, width, height, tileColumns, tileRows,
                                                count, interval)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SeasonState, number, name, episodes, status)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Chapter, start, name, image)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ReleaseDate, kind, date)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Details, studios, tags, chapters, imdbId, collectionTmdbId, birthPlace,
                                                department, episodeCount, trailerCount, extraCount, extraType, credit,
                                                budget, revenue, originalLanguage, releases, nextAirDate, nextSeason,
                                                nextEpisode)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Ratings, critics, audience, criticsFresh, audienceUpright, imdb)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(RequestInfo, status, progress, libraryId, seasons, requested, stale)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Item, id, kind, name, overview, tagline, officialRating,
                                                communityRating, criticRating, year, premiereDate, endDate, status,
                                                runtime, genres, people, seriesId, seriesName, seasonId, seasonName,
                                                index, parentIndex, primary, backdrop, thumb, logo, seriesPrimary,
                                                primaryAspect, user, childCount, collectionType, sources, trickplay,
                                                tmdbId, tvdbId, request, originalTitle, libraryId, webUrl,
                                                channel, channelId, channelThumb, views, published, details)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Row, id, title, kind, libraryId, items)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Home, featured, rows, libraries)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ItemPage, items, start, total)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(LibraryLanguages, audio, subtitles)

std::string LibraryQuery::key() const {
  char buf[64];
  std::snprintf(buf, sizeof buf, "s%d%c/d%d/w%d/", int(sort), descending ? 'd' : 'a', decade, int(watched));
  return libraryId + "/" + buf + genre;
}

std::string runtimeText(double seconds) {
  int m = int(seconds / 60.0 + 0.5);
  if (m <= 0) return "";
  if (m < 60) return std::to_string(m) + " min";
  int h = m / 60;
  m %= 60;
  return m ? std::to_string(h) + " h " + std::to_string(m) + " min" : std::to_string(h) + " h";
}

std::string episodeCode(const Item& e) {
  std::string s;
  if (e.parentIndex >= 0) s += "S" + std::to_string(e.parentIndex);
  if (e.index >= 0) s += (s.empty() ? "E" : " E") + std::to_string(e.index);
  return s;
}

bool isRequestId(const std::string& id) { return id.rfind("tmdb:", 0) == 0; }

bool isRequestItem(const Item& i) { return isRequestId(i.id); }

std::string requestItemId(ItemKind kind, const std::string& tmdbId) {
  return std::string(kind == ItemKind::Series ? "tmdb:tv:" : "tmdb:movie:") + tmdbId;
}

bool isPlayable(const Item& i) {
  if (isRequestItem(i)) return false;
  return i.kind == ItemKind::Movie || i.kind == ItemKind::Episode || i.kind == ItemKind::Video;
}

StopResult stopResult(double position, double runtime) {
  if (runtime <= 0) return StopResult::Resume;
  if (position >= runtime * kMaxResumeShare) return StopResult::Played;
  if (position < runtime * kMinResumeShare) return StopResult::NoResume;
  return StopResult::Resume;
}

bool resumePoint(double position, double runtime) {
  if (runtime <= 0) return position > 10;
  return position >= runtime * kMinResumeShare && position < runtime * kMaxResumeShare;
}

bool resumable(const Item& i) { return !i.user.played && resumePoint(i.user.position, i.runtime); }

void chooseSubtitles(Playable& p, const SubtitlePrefs& prefs) {
  p.selectSubtitle = -1;
  p.subtitleLanguage.clear();
  p.subtitlesOff = false;
  const std::string& lang = prefs.language;
  const std::string& mode = prefs.mode;
  if (mode == "None") {
    p.subtitlesOff = true;
    return;
  }
  bool embeddedInLang = false;
  if (!p.item.sources.empty())
    for (auto& s : p.item.sources[0].streams)
      embeddedInLang |= s.type == "Subtitle" && !s.external && !lang.empty() && s.language == lang;
  // Best external track: language match first, then the default flag;
  // forced tracks only where forced is what the mode wants.
  auto pick = [&](bool wantForced, bool needLang) {
    int best = -1, bestScore = -1;
    for (int i = 0; i < int(p.subtitles.size()); ++i) {
      const ExternalSubtitle& s = p.subtitles[i];
      if (s.forced != wantForced) continue;
      bool langOk = !lang.empty() && s.language == lang;
      if (needLang && !langOk) continue;
      int score = (langOk ? 2 : 0) + (s.isDefault ? 1 : 0);
      if (score > bestScore) best = i, bestScore = score;
    }
    return best;
  };
  if (mode == "Always") {
    p.subtitleLanguage = lang;
    if (!embeddedInLang) {
      p.selectSubtitle = pick(false, true);
      if (p.selectSubtitle < 0) p.selectSubtitle = pick(true, true);
    }
  } else if (mode == "OnlyForced") {
    p.selectSubtitle = pick(true, false);
  } else {
    // Default and Smart: the player shows default or forced tracks; an
    // external track flagged default counts too.
    for (int i = 0; i < int(p.subtitles.size()) && p.selectSubtitle < 0; ++i)
      if (p.subtitles[i].isDefault || p.subtitles[i].forced) p.selectSubtitle = i;
  }
}

namespace {

template <class T>
std::string ser(const T& v) {
  return json(v).dump();
}

template <class T>
bool deser(const std::string& s, T& v) {
  json j = json::parse(s, nullptr, false);
  if (j.is_discarded()) return false;
  try {
    v = j.get<T>();
  } catch (const json::exception&) {
    return false;
  }
  return true;
}

}  // namespace

std::string serialize(const Home& v) { return ser(v); }
std::string serialize(const Item& v) { return ser(v); }
std::string serialize(const ItemPage& v) { return ser(v); }
std::string serialize(const std::vector<Item>& v) { return ser(v); }
std::string serialize(const std::vector<std::string>& v) { return ser(v); }
std::string serialize(const std::vector<Row>& v) { return ser(v); }
std::string serialize(const LibraryLanguages& v) { return ser(v); }
std::string serialize(const Row& v) { return ser(v); }
std::string serialize(const Ratings& v) { return ser(v); }
bool deserialize(const std::string& s, Home& v) { return deser(s, v); }
bool deserialize(const std::string& s, Item& v) { return deser(s, v); }
bool deserialize(const std::string& s, ItemPage& v) { return deser(s, v); }
bool deserialize(const std::string& s, std::vector<Item>& v) { return deser(s, v); }
bool deserialize(const std::string& s, std::vector<std::string>& v) { return deser(s, v); }
bool deserialize(const std::string& s, std::vector<Row>& v) { return deser(s, v); }
bool deserialize(const std::string& s, LibraryLanguages& v) { return deser(s, v); }
bool deserialize(const std::string& s, Row& v) { return deser(s, v); }
bool deserialize(const std::string& s, Ratings& v) { return deser(s, v); }

}  // namespace mt::media
