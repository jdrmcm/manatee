// What the UI knows about media: items, rows, pages, search results and
// playable sources. Nothing here says where the data came from, so the
// online (Jellyfin) and offline (local store) repositories return the same
// types. These types also round-trip through JSON for the local store.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mt::media {

// Video: a web video (YouTube, a page yt-dlp reads, a media file address).
// Channel: a YouTube channel.
// Person: someone in the cast or crew (their own page).
enum class ItemKind { Other, Movie, Series, Season, Episode, Library, Video, Channel, Playlist, Person };
enum class ImageKind { Primary, Backdrop, Thumb, Logo, Chapter };

// An image in repository terms. The repository turns it into something
// the image loader can fetch.
struct ImageRef {
  std::string itemId;
  ImageKind kind = ImageKind::Primary;
  std::string tag;  // changes when the artwork changes
  int index = 0;    // backdrop or chapter number
  bool valid() const { return !itemId.empty() && !tag.empty(); }
};

struct UserState {
  bool played = false;
  double position = 0;       // resume point, seconds
  double playedPercent = 0;  // 0..100
  int unplayedCount = -1;    // series and seasons, -1 if unknown
  bool favorite = false;
  bool inProgress() const { return !played && position > 0; }
};

struct Person {
  std::string id, name, role, type;
  ImageRef image;
};

struct MediaStream {
  int index = -1;
  std::string type;  // Video, Audio, Subtitle
  std::string codec, language, title, videoRange;
  // Video: "HDR10", "HDR10Plus", "DOVI", "DOVIWithHDR10", "HLG", "SDR".
  // Audio: the codec's profile ("Dolby TrueHD + Dolby Atmos", "DTS-HD MA")
  // and the layout ("5.1", "7.1").
  std::string videoRangeType, profile, channelLayout;
  bool external = false, isDefault = false, forced = false;
  int width = 0, height = 0, channels = 0;
  int bitDepth = 0;  // video: bits per sample, 0 unknown
};

struct MediaSource {
  std::string id, container;
  std::string fileName;  // without its folder
  int64_t size = 0;
  int64_t bitrate = 0;
  bool directPlay = false;
  std::vector<MediaStream> streams;
};

// Scrub preview tiles: sheets of `tileColumns` x `tileRows` thumbnails,
// one every `interval` seconds.
struct TrickplayInfo {
  std::string mediaSourceId;
  int width = 0, height = 0;  // one thumbnail
  int tileColumns = 0, tileRows = 0;
  int count = 0;
  double interval = 0;
  bool valid() const { return width > 0 && height > 0 && tileColumns > 0 && tileRows > 0 && interval > 0; }
};

// ---------------------------------------------------------------- requests

// Where a title stands with the request service (Seerr).
enum class RequestStatus { None, Pending, Approved, Downloading, Partial, Available, Declined, Failed };

// One season of a show as the request service sees it.
struct SeasonState {
  int number = 0;
  std::string name;
  int episodes = 0;
  RequestStatus status = RequestStatus::None;
};

struct RequestInfo {
  RequestStatus status = RequestStatus::None;
  float progress = -1;               // 0..1 while the server downloads, -1 if unknown
  std::string libraryId;             // the library's item id once it is there
  std::vector<SeasonState> seasons;  // shows
  int64_t requested = 0;             // Unix seconds the user asked for it (requests view)
  bool stale = false;                // kept from an earlier answer; the service did not answer now
};

// A chapter of a film or episode, with its picture when the server made
// one.
struct Chapter {
  double start = 0;  // seconds
  std::string name;
  ImageRef image;
};

// A release of a film ("Theatrical", "Digital", "Physical") and its date.
struct ReleaseDate {
  std::string kind, date;  // ISO date
};

// What a detail or person page shows beyond the basics. Lists leave it
// empty.
struct Details {
  std::vector<std::string> studios;  // shows: the network first
  std::vector<std::string> tags;
  std::vector<Chapter> chapters;
  std::string imdbId;
  std::string collectionTmdbId;  // the TMDB collection (box set) a film is in
  std::string birthPlace;        // people
  std::string department;        // people: "Acting", "Directing"
  int episodeCount = 0;          // shows
  int trailerCount = -1, extraCount = -1;  // local trailers and special features, -1 unknown
  std::string extraType;         // an extra: "Trailer", "BehindTheScenes", ...
  std::string credit;            // on a person's page: their part in this title
  // From the request service.
  int64_t budget = 0, revenue = 0;  // US dollars
  std::string originalLanguage;     // ISO 639-1
  std::vector<ReleaseDate> releases;
  std::string nextAirDate;          // shows: the next episode's air date
  int nextSeason = -1, nextEpisode = -1;
};

// Ratings from the request service (Rotten Tomatoes and IMDb, through
// Seerr). -1 or 0 where it has none.
struct Ratings {
  int critics = -1, audience = -1;  // Rotten Tomatoes, percent
  bool criticsFresh = true;         // "Fresh" or "Certified Fresh", not "Rotten"
  bool audienceUpright = true;      // "Upright", not "Spilled"
  double imdb = 0;                  // out of 10
  bool any() const { return critics >= 0 || audience >= 0 || imdb > 0; }
};

struct Item {
  std::string id;
  ItemKind kind = ItemKind::Other;
  std::string name, overview, tagline, officialRating;
  std::string originalTitle;  // in its own language, when the server has it
  double communityRating = 0, criticRating = 0;
  int year = 0;
  std::string premiereDate, endDate, status;  // ISO dates; status for series
  double runtime = 0;                          // seconds
  std::vector<std::string> genres;
  std::vector<Person> people;
  // Episodes and seasons
  std::string seriesId, seriesName, seasonId, seasonName;
  int index = -1, parentIndex = -1;  // episode and season numbers
  // Artwork. Episodes fall back to their series for backdrop and logo.
  ImageRef primary, backdrop, thumb, logo, seriesPrimary;
  float primaryAspect = 0;  // width / height, 0 if unknown
  UserState user;
  int childCount = 0;
  std::string collectionType;  // libraries: movies, tvshows, ...
  std::vector<MediaSource> sources;
  TrickplayInfo trickplay;
  // Provider ids, matching library items to request service titles.
  std::string tmdbId, tvdbId;
  RequestInfo request;
  std::string libraryId;  // the server library it is in, when known
  // Items from other sites (media/media_url.h): the page address, and the
  // channel or uploader with its picture.
  std::string webUrl, channel, channelId;
  ImageRef channelThumb;
  // As the site words them. Videos: views ("1.2M views") and when it came
  // out ("3 years ago", "Apr 23, 2005"). Channels: subscribers and the
  // number of videos.
  std::string views, published;
  // Play this media source instead of the first (a remote control asked
  // for it). Not stored.
  std::string playSourceId;
  Details details;
};

// The resume rule, with the same numbers as Jellyfin's defaults
// (MinResumePct 5, MaxResumePct 90), so the app and the server agree on
// what is finished and what goes in Continue Watching. A stop before 5% of
// the runtime keeps no resume point; a stop at 90% or later counts as
// played and clears it.
constexpr double kMinResumeShare = 0.05;
constexpr double kMaxResumeShare = 0.90;

enum class StopResult { NoResume, Resume, Played };
// What stopping at `position` (seconds) leaves. With the runtime unknown
// (0) the position stays as it is.
StopResult stopResult(double position, double runtime);
// A position worth resuming from: 5% to 90% of the runtime, or past 10 s
// when the runtime is unknown.
bool resumePoint(double position, double runtime);
// Not played and at a resume point: Continue Watching, Resume buttons and
// the start position.
bool resumable(const Item& i);

// Titles from the request service that are not in the library have ids
// like "tmdb:movie:603" or "tmdb:tv:1399"; their artwork refs use the item
// id "tmdb" and the TMDB file path as the tag.
bool isRequestItem(const Item& i);
bool isRequestId(const std::string& id);
std::string requestItemId(ItemKind kind, const std::string& tmdbId);

enum class RowKind { ContinueWatching, NextUp, RecentlyAdded, Library, Discover };

struct Row {
  std::string id, title;
  RowKind kind = RowKind::Library;
  std::string libraryId;  // Library rows: "see all" target
  std::vector<Item> items;
};

struct Home {
  std::vector<Item> featured;   // hero banner
  std::vector<Row> rows;
  std::vector<Item> libraries;  // ItemKind::Library
};

enum class SortBy { Name, Added, Year, Rating };
enum class WatchFilter { All, Unwatched, Watched, InProgress };

struct LibraryQuery {
  std::string libraryId;
  std::string collectionType;
  SortBy sort = SortBy::Name;
  bool descending = false;
  std::string genre;
  int decade = 0;  // 1990 for the 1990s, 0 for any year
  WatchFilter watched = WatchFilter::All;
  int start = 0, limit = 60;
  // Identifies the filter and sort, not the page.
  std::string key() const;
};

struct ItemPage {
  std::vector<Item> items;
  int start = 0, total = 0;
};

// One search hit. Library results can play; request service results (not
// in the library) carry their request state in `item.request`.
struct SearchResult {
  enum class Source { Library, Request };
  Source source = Source::Library;
  Item item;
};

// What the signed-in user may ask the request service for.
struct RequestAccess {
  bool movies = false, shows = false;
  int moviesLeft = -1, showsLeft = -1;  // quota left, -1 for no limit
  int movieLimit = 0, showLimit = 0;    // per `movieDays` / `showDays` days
  int movieDays = 0, showDays = 0;
  bool partialRequests = true;  // seasons can be asked for one by one
};

// The answer to a request.
struct RequestOutcome {
  enum class Kind { Ok, NoPermission, Quota, Exists, Nothing, Blocked, SignedOut, Failed };
  Kind kind = Kind::Failed;
  std::string message;  // the service's own words
  RequestInfo info;     // with Ok: the new state
};

struct ExternalSubtitle {
  std::string url, title, language, codec;
  bool isDefault = false, forced = false;
};

// The user's subtitle choice on the server: a language ("eng") and a mode
// (Default, Always, OnlyForced, None, Smart).
struct SubtitlePrefs {
  std::string language, mode;
};

// Audio and subtitle choice kept on this device, for a library (its
// default) or for one show or movie (the user's pick in the player).
// Empty means Auto. Audio: a language ("jpn") or "#<track id>".
// Subtitles: "off", a language, a language with "/signs" (signs and songs
// only), or "#<track id>". Layout, for one file only (fileScope): a layout id
// (video/video_layout.h).
struct TrackPrefs {
  std::string audio, subtitles, layout;
};

// Languages (ISO 639-2 codes) seen in a library's files, most common first.
struct LibraryLanguages {
  std::vector<std::string> audio, subtitles;
};

// A picture height a web video can be downloaded at, and about how many
// bytes that takes (0 when unknown).
struct VideoQuality {
  int height = 0;
  int64_t bytes = 0;
};

// Everything the player needs to start an item.
struct Playable {
  Item item;
  std::string mediaSourceId, playSessionId;
  std::string url;                   // http(s) URL or local path
  std::vector<std::string> headers;  // sent with the stream and subtitle requests
  std::vector<ExternalSubtitle> subtitles;
  double startPosition = 0;          // resume point, seconds
  TrickplayInfo trickplay;
  // Subtitle choice from SubtitlePrefs: an external track to turn on (-1
  // none), a language for the player to prefer among embedded tracks, or
  // subtitles off.
  int selectSubtitle = -1;
  std::string subtitleLanguage;
  bool subtitlesOff = false;
  // Track plan from chooseTracks (media/tracks.h), resolved against the
  // player's own track list: the audio language (or "#<id>") to select,
  // and an embedded subtitle track by language (or "#<id>"), signs and
  // songs only when `subtitleSigns`. Empty leaves the player's choice.
  std::string audioLanguage;
  std::string subtitleTrack;
  bool subtitleSigns = false;
  bool local = false;  // plays a downloaded file
  // Sound from a separate stream or file (YouTube), added as an external
  // audio track. Empty: `url` has the sound.
  std::string audioUrl;
};

// What a playback report carries for remote controls (the phone's
// Jellyfin app shows it): volume, the streams in Jellyfin's numbers, and
// the queue with the playing entry.
struct PlayerReport {
  bool valid = false;
  int volume = 100;
  bool muted = false;
  int audioStream = -1, subtitleStream = -1;  // -1: unknown or off
  struct Entry {
    std::string id, playlistItemId;
  };
  std::vector<Entry> queue;
  std::string playlistItemId;
};

// Picks subtitles for `p` (fills selectSubtitle, subtitleLanguage and
// subtitlesOff) from the item's streams and external files.
void chooseSubtitles(Playable& p, const SubtitlePrefs& prefs);

// ---------------------------------------------------------------- downloads

enum class DownloadState { None, Queued, Downloading, Paused, Done, Failed, Unavailable };

// Download state of one item, or of everything asked for under a season or
// show (`items` downloads, `done` of them complete).
struct DownloadInfo {
  DownloadState state = DownloadState::None;
  float progress = 0;  // 0..1
  int items = 0, done = 0;
  int64_t bytes = 0, total = 0;
  std::string error;
};

// One download as the downloads view shows it.
struct DownloadEntry {
  Item item;  // metadata as downloaded; series and season ids for grouping
  DownloadState state = DownloadState::Queued;
  std::string error;
  int64_t total = 0, done = 0;  // bytes of the media file
  int64_t extra = 0;            // subtitles, trickplay
  double rate = 0;              // bytes per second while downloading
  std::string volumeId;
  int64_t added = 0, completed = 0;  // Unix seconds
  bool watched = false;
};

// A place downloads can go: internal storage or a mounted card.
struct Volume {
  std::string id;     // "internal", or the id written in the card's marker file
  std::string path;   // where downloads go on it
  std::string label;  // "Internal storage", "microSD card", a volume label
  bool removable = false, available = false;
  bool fat = false;             // FAT32: no file over 4 GB
  int64_t total = 0, free = 0;  // bytes
};

struct StorageInfo {
  Volume current;               // where new downloads go
  std::vector<Volume> volumes;  // to pick from, current included
  int64_t used = 0;             // bytes of downloads on `current`
};

// Display helpers shared by every front end.
std::string runtimeText(double seconds);                // "1 h 52 min"
std::string episodeCode(const Item& e);                 // "S2 E5"
bool isPlayable(const Item& i);

// Local store format (JSON text). False if the text does not parse.
std::string serialize(const Home& v);
std::string serialize(const Item& v);
std::string serialize(const ItemPage& v);
std::string serialize(const std::vector<Item>& v);
std::string serialize(const std::vector<std::string>& v);
std::string serialize(const std::vector<Row>& v);
std::string serialize(const LibraryLanguages& v);
std::string serialize(const Row& v);
std::string serialize(const Ratings& v);
bool deserialize(const std::string& s, Home& v);
bool deserialize(const std::string& s, Item& v);
bool deserialize(const std::string& s, ItemPage& v);
bool deserialize(const std::string& s, std::vector<Item>& v);
bool deserialize(const std::string& s, std::vector<std::string>& v);
bool deserialize(const std::string& s, std::vector<Row>& v);
bool deserialize(const std::string& s, LibraryLanguages& v);
bool deserialize(const std::string& s, Row& v);
bool deserialize(const std::string& s, Ratings& v);

}  // namespace mt::media
