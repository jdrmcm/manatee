// Download queue: original files, no transcode, with subtitles, artwork and
// trickplay sheets, for the offline library.
//
// A few transfers run at once (2 by default); the rest wait in the order
// they were asked for. Downloads through yt-dlp (YouTube) run one at a
// time with a pause between them, to stay well under YouTube's limits. The media file is written to "<name>.part" and
// renamed when complete. Every 32 MB the part file is synced to disk and
// the synced length saved, so a resume after a kill or power loss starts
// from bytes known to be good, with an HTTP range request. A dropped
// connection retries with a growing delay; nothing polls in between.
//
// State lives in the local store (media/offline_store.h); the manager keeps
// a copy in memory for the UI. Calls from the main thread never wait on the
// network or the disk.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/tasks.h"
#include "media/cache_store.h"
#include "media/offline_store.h"
#include "media/volumes.h"
#include "net/http.h"

namespace mt::media {

// Downloads that come from a page address rather than the Jellyfin server
// go through this (yt-dlp, media/ytdlp.h). Called on download threads.
class WebSource {
 public:
  enum class Result { Done, Retry, Failed, Stopped, NoSpace };
  struct Job {
    DownloadRow* row = nullptr;  // fills in item metadata, file names, sizes
    std::string dir;             // the download's own folder, made already
    std::shared_ptr<std::atomic<bool>> cancel;
    std::function<void(int64_t done, int64_t total, double rate)> progress;
    // False when the volume lacks room for `bytes` more (plus the margin).
    std::function<bool(int64_t bytes)> roomFor;
  };
  virtual ~WebSource() = default;
  virtual Result fetch(Job& job, std::string& error) = 0;
};

class DownloadManager {
 public:
  struct Server {
    std::string url, userId, deviceId, authHeader;
    bool valid() const { return !url.empty(); }
  };

  // `folderPrefix` keeps different servers and users apart on a volume.
  // `artDir` holds artwork on internal storage, so pages keep their
  // pictures while a card is out. Everything given must outlive the
  // manager.
  DownloadManager(CacheStore* store, net::Transport* transport, MainQueue* main, VolumeList* volumes,
                  std::string artDir, std::string folderPrefix, int concurrency = 2);
  ~DownloadManager();

  // Where to download from. An empty server holds the queue (offline). A
  // new address restarts running transfers there at once (they resume
  // with a range request).
  void setServer(const Server& s);
  // Worker thread: a transfer from this address lost its connection.
  std::function<void(const std::string&)> onNetError;
  // Downloads by address (media/media_url.h ids): may they use the
  // network, and what runs yt-dlp for them. Direct file addresses need no
  // source. These do not wait for the Jellyfin server.
  void setWebAllowed(bool allowed);
  void setWebSource(WebSource* s);
  // Download thread, after a web download's files and pictures: more to
  // keep in its folder (a YouTube video's comments). Its failures do not
  // fail the download. Setting it waits for a call in progress to end.
  using WebExtras = std::function<void(const Item& item, const std::string& dir,
                                       const std::shared_ptr<std::atomic<bool>>& cancel)>;
  void setWebExtras(WebExtras f);
  // Volume for new downloads.
  void setVolume(const std::string& id);
  std::string volume() const;
  // Bytes kept free on a volume.
  int64_t reserveBytes = 256ll << 20;
  // First retry after a dropped connection, seconds; doubles up to 5 min.
  double retryDelay = 5.0;
  // Seconds between the end of one yt-dlp download and the start of the
  // next.
  double ytdlpGap = 5.0;

  // Movie or episode: that one. Season or show: asks the server for its
  // episodes, then queues each. An item with a web id (and `webUrl`) comes
  // from its address instead; `maxHeight` caps its picture (0: 1080).
  void add(const Item& item, int maxHeight = 0);
  void pause(const Item& item, bool pause);
  void remove(const Item& item);
  // Removes downloads `watched` says yes to. Returns how many.
  int removeIf(const std::function<bool(const DownloadEntry&)>& watched);

  DownloadInfo info(const Item& item) const;
  std::vector<DownloadEntry> entries() const;
  bool has(const std::string& itemId) const;
  bool any() const;
  // Show and season metadata kept for offline pages.
  std::vector<Item> meta() const;
  // Replaces the stored copy of a downloaded item's metadata (fresher user
  // data from the server).
  void updateItem(const Item& item);
  // Sets the library of a movie, or of a show and its episodes.
  void setLibrary(const std::string& key, const std::string& libraryId);

  // A complete download on a mounted volume: fills the local file,
  // subtitles and trickplay. False otherwise (`why` says).
  bool localPlayable(const std::string& itemId, Playable& out, std::string* why = nullptr) const;
  std::string artPath(const ImageRef& ref) const;  // empty if not stored
  // The folder of a complete download on a mounted volume, else empty.
  std::string folderOf(const std::string& itemId) const;
  std::string trickplayPath(const std::string& itemId, int tile) const;

  // Re-reads the mount table (a card came or went).
  void refreshVolumes();
  bool volumeMounted(const std::string& id) const;

  uint64_t version() const { return version_; }
  // Goes up only when the set of finished downloads changes.
  uint64_t libraryVersion() const { return libraryVersion_; }
  // No transfer running or queued to run now. For tests.
  bool idle() const;
  bool waitIdle(int ms);

  // Art and side files for one item, relative names. Public for tests.
  static std::string artName(const ImageRef& ref);

 private:
  struct Job;
  void load();
  void pump(bool fromControl = false);  // starts queued jobs; lock held
  void run(std::shared_ptr<Job> job);
  void addOne(const Item& item, int maxHeight = 0);
  void addGroup(const Item& item);
  void save(const DownloadRow& r);
  void bump(bool throttle = false);
  void finishRemove(const DownloadRow& row);
  void collectGarbage();
  void control();            // retry timer and mount watcher thread
  void kick();
  bool fetchMeta(const std::string& id, const Server& srv, Job& job, Item& out, int* status = nullptr);
  bool fetchExtras(DownloadRow& row, Job& job, const Server& srv, const std::string& folderPath);
  bool fetchFile(const std::string& url, const std::string& path, const Server& srv, Job& job,
                 int64_t* bytes = nullptr);
  enum class Transfer { Done, Retry, Failed, Stopped, DiskFull, NoSpace };
  Transfer fetchMedia(DownloadRow& row, Job& job, const std::string& url, const std::vector<std::string>& headers,
                      const std::string& folderPath, bool fat, std::string& error);
  Transfer fetchWeb(DownloadRow& row, Job& job, const std::string& folderPath, bool fat, std::string& error);
  // A queued job may start now (its server or the web is there).
  bool canRun(const Job& j) const;
  DownloadEntry entryOf(const Job& j) const;
  DownloadState shownState(const Job& j) const;

  CacheStore* store_;
  net::Transport* transport_;
  MainQueue* main_;
  VolumeList* volumes_;
  std::string artDir_, prefix_;
  int concurrency_;

  mutable std::mutex mu_;
  std::map<std::string, std::shared_ptr<Job>> jobs_;
  std::map<std::string, Item> meta_;
  std::map<std::string, Volume> mounted_;
  Server server_;
  bool webAllowed_ = false;
  WebSource* web_ = nullptr;
  std::mutex extrasMu_;  // held while webExtras_ runs
  WebExtras webExtras_;  // under extrasMu_
  std::string volume_ = VolumeList::kInternal;
  int64_t nextOrder_ = 1;
  double ytdlpNextAt_ = 0;  // steady seconds: the next yt-dlp download waits until then
  int running_ = 0;
  bool stopping_ = false;
  std::atomic<uint64_t> version_{1};
  std::atomic<uint64_t> libraryVersion_{1};
  std::atomic<int64_t> lastNotify_{0};
  std::atomic<bool> notifyPending_{false};

  std::thread control_;
  int wakeFd_ = -1;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  TaskPool io_{1, "mt-dl-io"};
  TaskPool pool_;  // last: its threads stop before the members they use go
};

}  // namespace mt::media
