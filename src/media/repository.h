// What the UI asks for, without knowing where answers come from. The
// Jellyfin repository answers from the local store first and then from the
// server; an offline repository can answer from the store alone with the
// same types and the same calls.
//
// Every callback runs on the main thread (through MainQueue::drain). A call
// may answer twice: first with `cached` set and `final` clear, then with
// fresh data and `final` set. A failed refresh after a cached answer comes
// back with `ok` clear, `cached` set: keep showing what you have.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "media/image_loader.h"
#include "media/model.h"

namespace mt::media {

class YoutubeRepository;

template <class T>
struct Result {
  T value{};
  bool ok = false;
  bool cached = false;
  bool final = true;
  std::string error;
};

template <class T>
using Callback = std::function<void(const Result<T>&)>;

class Repository {
 public:
  virtual ~Repository() = default;

  virtual void home(Callback<Home> cb) = 0;
  virtual void item(const std::string& id, Callback<Item> cb) = 0;
  virtual void seasons(const std::string& seriesId, Callback<std::vector<Item>> cb) = 0;
  virtual void episodes(const std::string& seriesId, const std::string& seasonId,
                        Callback<std::vector<Item>> cb) = 0;
  // The episode to play next for a series; `ok` clear when there is none.
  virtual void nextUp(const std::string& seriesId, Callback<Item> cb) = 0;
  // The episode after `episode`; `ok` clear at the end of the series.
  virtual void nextEpisode(const Item& episode, Callback<Item> cb) = 0;
  virtual void libraryPage(const LibraryQuery& q, Callback<ItemPage> cb) = 0;
  virtual void genres(const std::string& libraryId, Callback<std::vector<std::string>> cb) = 0;
  virtual void search(const std::string& text, Callback<std::vector<SearchResult>> cb) = 0;
  // Direct play source for a movie or episode, with external subtitles.
  virtual void playable(const Item& item, Callback<Playable> cb) = 0;

  // Artwork as something the image loader can fetch. `maxWidth` in pixels.
  virtual ImageRequest image(const ImageRef& ref, int maxWidth) const = 0;
  // One trickplay sheet for scrub previews.
  virtual ImageRequest trickplayTile(const Playable& p, int tile) const = 0;

  // Playback state. Fire and forget.
  virtual void reportStart(const Playable& p, double position, bool paused) = 0;
  virtual void reportProgress(const Playable& p, double position, bool paused) = 0;
  virtual void reportStop(const Playable& p, double position) = 0;
  virtual void setPlayed(const std::string& itemId, bool played, Callback<UserState> cb) = 0;

  // Goes up whenever played state or resume points change, so screens know
  // to refresh when they come back into view.
  virtual uint64_t userDataVersion() const = 0;
  // False after a request failed to reach the server, true after one did.
  virtual bool reachable() const = 0;

  // ---- Downloads and the offline library. Online-only repositories keep
  // the defaults.

  // Serving downloads only (no server, or by choice).
  virtual bool offline() const { return false; }
  // Downloads only because the user asked, not because the server is gone.
  virtual bool offlineByChoice() const { return false; }
  virtual void setOffline(bool on) {}
  // A server session exists (offline libraries can run without one).
  virtual bool signedIn() const { return true; }
  // Downloads can start (signed in, server reachable, network allowed).
  virtual bool canDownload() const { return false; }

  // Movie or episode: that file. Season or show: every episode in it.
  virtual void download(const Item& item) {}
  // Same scopes as download(). Pausing a group pauses what is not done.
  virtual void pauseDownload(const Item& item, bool pause) {}
  // Cancels and deletes the files.
  virtual void removeDownload(const Item& item) {}
  // Removes downloads that are played. Returns how many.
  virtual int removeWatchedDownloads() { return 0; }
  // Bytes download() would fetch: the file, or the files of every episode
  // in a season or show. `ok` clear when unknown.
  virtual void downloadSize(const Item& item, Callback<int64_t> cb) {}
  virtual DownloadInfo downloadInfo(const Item& item) const { return {}; }
  virtual std::vector<DownloadEntry> downloadEntries() const { return {}; }
  virtual StorageInfo storage() const { return {}; }
  virtual void setDownloadVolume(const std::string& volumeId) {}
  // Goes up whenever a download changes state or makes progress.
  virtual uint64_t downloadsVersion() const { return 0; }
  // Saves the playback position on this device only (sleep, kill, power
  // loss). Cheap; call every few seconds.
  virtual void savePosition(const Playable& p, double position) {}

  // ---- Videos by address (a pasted URL; later YouTube). Items get web
  // ids (media/media_url.h); play them with playable() and download them
  // with download() like any other item.

  // Makes an item from a typed or pasted address: a media file at once,
  // a page through yt-dlp (title, channel, length, thumbnail).
  virtual void lookupUrl(const std::string& text, Callback<Item> cb) {}
  // Downloads a web video with its picture no taller than `maxHeight`
  // (0: the default, 1080).
  virtual void downloadVideo(const Item& item, int maxHeight) { download(item); }
  // The sizes a web video can be downloaded at (asks yt-dlp; the answer
  // also makes Play start sooner).
  virtual void videoQualities(const Item& item, Callback<std::vector<VideoQuality>> cb) {}

  // ---- YouTube pages (media/youtube_repository.h), with or without a
  // Jellyfin session. Null when there is none.
  virtual YoutubeRepository* youtube() { return nullptr; }

  // ---- Audio and subtitle choice (media/tracks.h), kept on this device
  // per server. `scope` comes from libraryScope() or ownScope().
  virtual TrackPrefs trackPrefs(const std::string& scope) const { return {}; }
  virtual void setTrackPrefs(const std::string& scope, const TrackPrefs& prefs) {}
  // Audio and subtitle languages found in a library, most common first.
  virtual void languages(const std::string& libraryId, Callback<LibraryLanguages> cb) {}

  // ---- More for detail and person pages. Each answers like item() (the
  // store, then the server); repositories that lack one never answer, and
  // the page leaves that part out.

  // Titles like this one in the library.
  virtual void similar(const Item& item, Callback<std::vector<Item>> cb) {}
  // Local trailers, then special features; playable items.
  virtual void extras(const Item& item, Callback<std::vector<Item>> cb) {}
  // The box set a film is in (its name as the title, its films oldest
  // first); `ok` clear when it is in none.
  virtual void collection(const Item& item, Callback<Row> cb) {}
  // A person's details: a library person by id, or one from the request
  // service ("tmdbp:<id>"). `p` fills in the name and picture until then.
  virtual void person(const Person& p, Callback<Item> cb) {}
  // Their films and shows in the library, newest first, with their part
  // in `details.credit`.
  virtual void personItems(const Item& person, Callback<std::vector<Item>> cb) {}
  // From the request service: ratings, titles it recommends after this
  // one, and a person's wider filmography (by `tmdbId`).
  virtual void ratings(const Item& item, Callback<Ratings> cb) {}
  virtual void recommended(const Item& item, Callback<std::vector<Item>> cb) {}
  virtual void personCredits(const Item& person, Callback<std::vector<Item>> cb) {}

  // ---- Requests (Seerr). Repositories without a request service keep the
  // defaults. Titles not in the library have ids from requestItemId(), and
  // item(), seasons() and episodes() answer for them too.

  // A request service is linked (it may be out of reach now).
  virtual bool requestsLinked() const { return false; }
  // Linked, signed in and reachable: discovery, search and requests work.
  virtual bool canRequest() const { return false; }
  // Discovery rows (trending, popular, upcoming) for the home screen.
  virtual void discover(Callback<std::vector<Row>> cb) {}
  // The user's requests, newest first.
  virtual void requests(Callback<std::vector<Item>> cb) {}
  // What the user may request and how much quota is left.
  virtual void requestAccess(Callback<RequestAccess> cb) {}
  // The request service's view of a library title (matched by provider
  // id), for asking for seasons the library lacks. `ok` clear if unknown.
  virtual void requestView(const Item& item, Callback<Item> cb) {}
  // Asks for a movie, or a show's `seasons` (empty: all of them).
  virtual void request(const Item& item, const std::vector<int>& seasons, Callback<RequestOutcome> cb) {}
};

}  // namespace mt::media
