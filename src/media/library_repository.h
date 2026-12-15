// The repository the UI talks to. It answers from the server (through
// JellyfinRepository) or from the downloads (OfflineRepository), owns the
// download queue and the local progress store, and moves between online and
// offline without the UI knowing which one answers.
//
// Start: with no network route at all (radios off) it is offline before
// the first frame and opens no socket. Otherwise it checks the server with
// a short timeout while the home screen shows cached rows; with downloads
// on the device the first home answer waits up to 0.4 s for that check. If
// the server is not there and downloads exist, it goes offline. While offline it looks for the server
// every 20 s (a route check first, so this costs nothing with radios off)
// and goes back online when it answers; screens refresh in place.
//
// Mode changes bump userDataVersion(), so the open screen fetches again;
// answers still in flight from the old mode are dropped.
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include "media/downloads.h"
#include "media/jellyfin_repository.h"
#include "media/offline_repository.h"
#include "media/seerr.h"
#include "media/server_address.h"
#include "media/sync.h"
#include "media/volumes.h"
#if MANATEE_YOUTUBE
#include "media/media_tools.h"
#include "media/youtube_repository.h"
#include "media/ytdlp.h"
#endif

namespace mt::media {

class LibraryRepository : public Repository {
 public:
  struct Options {
    Session session;              // may be invalid: offline only
    bool networkAllowed = true;   // false: never touch the network
    std::string artDir;           // offline artwork
    std::string folderPrefix;     // per server and user, on each volume
    std::string volume;           // where new downloads go
    SubtitlePrefs prefs;          // last known; the server's replace them
    SeerrSession seerr;           // may be invalid: Seerr not linked
#if MANATEE_YOUTUBE
    MediaTools* tools = nullptr;  // yt-dlp for videos by address; may be null
    YoutubeAuth* youtubeAuth = nullptr;  // the YouTube account; may be null
#endif
  };

  // `store`, `transport`, `main` and `volumes` must outlive it.
  LibraryRepository(Options o, CacheStore* store, net::Transport* transport, MainQueue* main, VolumeList* volumes);
  ~LibraryRepository() override;

  // Decides the starting mode and checks the server. Main thread.
  void start();
  bool busy() const;  // the Jellyfin, Seerr and YouTube parts
  void flush(int ms);
  // Main thread, after a server check: new subtitle preferences.
  std::function<void(const SubtitlePrefs&)> onPrefs;
  // Main thread: online or offline changed, or the session expired.
  std::function<void()> onModeChange;
  // Main thread: the download volume changed (its id, to save).
  std::function<void(const std::string&)> onVolumeChange;
  // Main thread: the Seerr session changed after a quiet relink (save it),
  // or is gone (null).
  std::function<void(const SeerrSession*)> onSeerrSession;
  // Links Seerr (or unlinks with null). Main thread.
  void setSeerr(const SeerrSession* s);
  // Main thread: the address in use changed (Jellyfin or Seerr).
  std::function<void()> onAddressChange;
  struct Addresses {
    std::string main, local;
    bool onLocal = false;
  };
  Addresses jellyfinAddresses() const;
  Addresses seerrAddresses() const;  // empty when Seerr is not linked
  // New local addresses (empty: none). The main ones change by opening the
  // repository again. Main thread.
  void setLocalAddresses(const std::string& jellyfin, const std::string& seerr);
  // The server Id the local Jellyfin address must answer with.
  std::string serverId() const;
  // Both Jellyfin addresses and the one in use (null with no session).
  std::shared_ptr<ServerBase> jellyfinBase() const { return jfBase_; }
  // Main thread: what playback reports carry for remote controls.
  std::function<PlayerReport(const Playable&)> playerReport;
  // The Jellyfin address requests and streams use now.
  std::string serverBaseUrl() const { return jfBase_ ? jfBase_->url() : std::string(); }
  // A stream from `base` keeps stalling: check that address.
  void streamStalled(const std::string& base) {
    if (jfKeeper_) jfKeeper_->failed(base);
  }
  bool hasDownloads() const { return downloads_->any(); }
  DownloadManager& downloads() { return *downloads_; }
  // Runs a sync pass now (tests and scripts).
  void syncNow();
  bool syncing() const { return syncing_; }

  void home(Callback<Home> cb) override;
  void item(const std::string& id, Callback<Item> cb) override;
  void seasons(const std::string& seriesId, Callback<std::vector<Item>> cb) override;
  void episodes(const std::string& seriesId, const std::string& seasonId, Callback<std::vector<Item>> cb) override;
  void nextUp(const std::string& seriesId, Callback<Item> cb) override;
  void nextEpisode(const Item& episode, Callback<Item> cb) override;
  void libraryPage(const LibraryQuery& q, Callback<ItemPage> cb) override;
  void genres(const std::string& libraryId, Callback<std::vector<std::string>> cb) override;
  void search(const std::string& text, Callback<std::vector<SearchResult>> cb) override;
  void playable(const Item& item, Callback<Playable> cb) override;
  void lookupUrl(const std::string& text, Callback<Item> cb) override;
  void downloadVideo(const Item& item, int maxHeight) override;
  void videoQualities(const Item& item, Callback<std::vector<VideoQuality>> cb) override;
  // The next playable() of this web video asks yt-dlp again (its stream
  // addresses expired).
  void forgetResolve(const std::string& id);
  // Downloads of library items (not videos by address).
  bool hasLibraryDownloads() const;
#if MANATEE_YOUTUBE
  YoutubeRepository* youtube() override { return youtube_.get(); }
#endif
  ImageRequest image(const ImageRef& ref, int maxWidth) const override;
  ImageRequest trickplayTile(const Playable& p, int tile) const override;
  void reportStart(const Playable& p, double position, bool paused) override;
  void reportProgress(const Playable& p, double position, bool paused) override;
  void reportStop(const Playable& p, double position) override;
  void setPlayed(const std::string& itemId, bool played, Callback<UserState> cb) override;
  void savePosition(const Playable& p, double position) override;
  uint64_t userDataVersion() const override;
  bool reachable() const override;

  bool offline() const override { return offline_; }
  bool offlineByChoice() const override { return offline_ && manual_; }
  void setOffline(bool on) override;
  bool signedIn() const override { return online_ && sessionOk_; }
  bool canDownload() const override;
  void download(const Item& item) override;
  void downloadSize(const Item& item, Callback<int64_t> cb) override;
  void pauseDownload(const Item& item, bool pause) override;
  void removeDownload(const Item& item) override;
  int removeWatchedDownloads() override;
  DownloadInfo downloadInfo(const Item& item) const override;
  std::vector<DownloadEntry> downloadEntries() const override;
  StorageInfo storage() const override;
  void setDownloadVolume(const std::string& volumeId) override;
  uint64_t downloadsVersion() const override { return downloads_->version(); }

  TrackPrefs trackPrefs(const std::string& scope) const override;
  void setTrackPrefs(const std::string& scope, const TrackPrefs& prefs) override;
  void languages(const std::string& libraryId, Callback<LibraryLanguages> cb) override;

  void similar(const Item& item, Callback<std::vector<Item>> cb) override;
  void extras(const Item& item, Callback<std::vector<Item>> cb) override;
  void collection(const Item& item, Callback<Row> cb) override;
  void person(const Person& p, Callback<Item> cb) override;
  void personItems(const Item& person, Callback<std::vector<Item>> cb) override;
  void ratings(const Item& item, Callback<Ratings> cb) override;
  void recommended(const Item& item, Callback<std::vector<Item>> cb) override;
  void personCredits(const Item& person, Callback<std::vector<Item>> cb) override;

  bool requestsLinked() const override { return seerr_ && !seerr_->signedOut(); }
  bool canRequest() const override;
  void discover(Callback<std::vector<Row>> cb) override;
  void requests(Callback<std::vector<Item>> cb) override;
  void requestAccess(Callback<RequestAccess> cb) override;
  void requestView(const Item& item, Callback<Item> cb) override;
  void request(const Item& item, const std::vector<int>& seasons, Callback<RequestOutcome> cb) override;

  // True when a default network route exists (/proc/net/route, ipv6_route).
  static bool hasNetworkRoute();

 private:
  enum class Probe { Pending, Ok, Unauthorized, Unreachable };
  Repository& src();
  const Repository& src() const;
  Probe probe(SubtitlePrefs& prefs);
  void applyProbe(Probe p, const SubtitlePrefs& prefs);
  void goOffline(bool manual);
  void goOnline();
  void startProbe();
  void scheduleSync(int delayMs);
  void syncPass();
  template <class Send>
  void clearStaleResumes(Send& send);
  void watch();
  DownloadManager::Server server() const;
  void addressChanged();
  void makeSeerrKeeper();
  template <class T>
  Callback<T> guard(Callback<T> cb, std::function<void(T&)> fix = nullptr);
  void overlay(Item& it) const { states_->apply(it, true); }
  void finishPlayable(Playable& p, bool fromServer);
  void webPlayable(const Item& item, Callback<Playable> cb);
#if MANATEE_YOUTUBE
  void waitStreamReady(const WebVideo& v);  // worker thread
  // A video yt-dlp resolved in the last few minutes, so Play after a
  // lookup does not ask again.
  bool cachedWeb(const std::string& id, WebVideo& out);
#endif
  template <class T>
  void fail(const Callback<T>& cb, const std::string& error);

  Options opts_;
  CacheStore* store_;
  net::Transport* transport_;
  MainQueue* main_;
  VolumeList* volumes_;
  std::string authHeader_;

  std::unique_ptr<LocalStates> states_;
  // Before online_: its report thread ends them.
  std::unique_ptr<OpenPlaybacks> open_;
  std::mutex liveMu_;
  std::vector<std::string> live_;      // items playing now, reported to the server
  std::vector<std::string> stopping_;  // their stop report not answered yet
  std::unique_ptr<DownloadManager> downloads_;
  std::unique_ptr<OfflineRepository> offlineRepo_;
  std::unique_ptr<JellyfinRepository> online_;
  std::unique_ptr<SeerrRepository> seerr_;
#if MANATEE_YOUTUBE
  std::unique_ptr<YtdlpSource> ytdlp_;
  std::unique_ptr<YoutubeRepository> youtube_;  // after downloads_ and states_: its hooks use them
  std::mutex webMu_;
  std::map<std::string, std::pair<int64_t, WebVideo>> webCache_;  // id -> (steady ms, video)
#endif
  std::shared_ptr<ServerBase> jfBase_;
  // Shared so callbacks on worker threads can hold them weakly.
  std::shared_ptr<AddressKeeper> jfKeeper_, seerrKeeper_;

  // Main thread.
  bool manual_ = false;
  bool sessionOk_ = true;
  uint64_t gen_ = 1;
  uint64_t ownVersion_ = 1;
  uint64_t seerrBase_ = 0;  // versions of Seerr repositories replaced so far
  SubtitlePrefs prefs_;
  // Read from workers too.
  std::atomic<bool> offline_{false};
  std::atomic<bool> stop_{false};
  std::atomic<bool> syncing_{false};
  std::atomic<bool> probing_{false};
  std::atomic<bool> serverOk_{false};
  std::atomic<int64_t> syncAt_{0};  // steady ms; 0 none

  std::mutex mu_;
  std::condition_variable cv_;       // server check finished
  std::condition_variable watchCv_;  // wakes the watcher
  Probe probeState_ = Probe::Pending;  // under mu_
  std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  std::thread watcher_;
  TaskPool bg_{4, "mt-library"};  // last: its threads stop before the members they use go
};

}  // namespace mt::media
