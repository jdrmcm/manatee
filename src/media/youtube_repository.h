// Answers for the YouTube pages. Online, from InnerTube (media/innertube.h)
// with the last answer kept in the local store, so a page opens at once
// and refreshes behind, like the Jellyfin pages. Offline, from the
// downloads alone: nothing calls InnerTube or yt-dlp.
//
// YouTube counts as online when the network is allowed, the user has not
// chosen downloads only, a network route exists, and YouTube answered the
// last request (a failed one makes it offline for 20 s, then it tries
// again). The Jellyfin server plays no part.
//
// Without an account there is no home feed, so the YouTube tab is built
// from this device: videos played (in progress first), downloads, and
// channels opened, kept in the store under yt/ keys.
//
// Callbacks run on the main thread, as for Repository.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/tasks.h"
#include "media/cache_store.h"
#include "media/innertube.h"
#include "media/repository.h"
#include "net/http.h"

namespace mt::media {

class YoutubeRepository {
 public:
  struct Hooks {
    // Every download, any state. Any thread.
    std::function<std::vector<DownloadEntry>()> downloads;
    // Puts this device's progress and played state on an item. Any thread.
    std::function<void(Item&)> overlay;
    // Downloads only by choice (the Offline tab). Main thread.
    std::function<bool()> offlineByChoice;
    // A default network route exists.
    std::function<bool()> route;
    // The folder of a complete download on a mounted volume, else empty.
    // Any thread.
    std::function<std::string(const std::string& itemId)> downloadDir;
  };

  // `store`, `transport` and `main` must outlive it.
  YoutubeRepository(CacheStore* store, net::Transport* transport, MainQueue* main, bool networkAllowed, Hooks hooks);
  ~YoutubeRepository();

  // Main thread.
  bool online();
  bool networkAllowed() const { return networkAllowed_; }
  // Goes up when online() changes or the played and opened lists change.
  uint64_t version() const { return version_; }
  bool busy() const { return !pool_.idle(); }

  // Rows for the YouTube tab. Online: Continue watching, Downloaded,
  // Watched, Channels. Offline: Continue watching, Recently added, then a
  // row per channel.
  void home(Callback<std::vector<Row>> cb);
  // Offline: titles and channels of the downloads.
  void search(const std::string& query, Callback<YtFeed> cb);
  void video(const std::string& videoId, Callback<YtVideoPage> cb);
  void channel(const std::string& channelId, Callback<YtChannelPage> cb);
  // The next part of a list. `endpoint` is "search", "next" or "browse";
  // `channel`, when given, fills in the channel on videos that lack it.
  void more(const std::string& endpoint, const std::string& token, const Item* channel, Callback<YtFeed> cb);

  // A page of a video's comments or of a thread's replies. `token` comes
  // from YtCommentsInfo, a sort, `more` or a comment's repliesToken; empty
  // asks YouTube for the video's first page. For the first page
  // (`firstPage`), offline or when YouTube fails, the page kept with a
  // download answers instead (`saved` set).
  void comments(const std::string& videoId, const std::string& token, bool firstPage, Callback<YtComments> cb);
  // A download of the video keeps its first page of comments.
  bool hasSavedComments(const std::string& videoId) const;
  // Download thread: keeps the first page of Top comments, with the
  // authors' pictures, in a download's folder. Two InnerTube requests;
  // false when YouTube did not answer. Nothing to do if already there.
  bool saveComments(const std::string& videoId, const std::string& dir,
                    const std::shared_ptr<std::atomic<bool>>& cancel);
  // Ends requests in flight (before the downloads stop calling in).
  void stop() { *cancel_ = true; }

  // A video played on this device (the Watched row) and a channel opened
  // (the Channels row).
  void remember(const Item& video);
  void rememberChannel(const Item& channel);
  // This device's progress on items of an answer kept by a screen.
  void apply(std::vector<Item>& items) const;

  // Something was played, opened or downloaded here (the app opens on the
  // YouTube tab when there is no Jellyfin session).
  bool used() const;
  // Downloaded YouTube videos, newest first. Any thread.
  std::vector<DownloadEntry> downloaded() const;

 private:
  enum class Fetch { Ok, Unreachable, Failed };
  Fetch post(const std::string& endpoint, const std::string& body, std::string& out, std::string& error);
  template <class T>
  void deliver(const Callback<T>& cb, Result<T> r);
  template <class T>
  void cachedThenFetch(const std::string& key, Callback<T> cb, std::function<bool(T&, std::string&)> fetch);
  void overlay(std::vector<Item>& items) const;
  void overlay(Item& it) const;
  std::vector<Item> loadList(const std::string& key) const;
  bool loadSaved(const std::string& videoId, YtComments& out) const;
  // The first page of comments, from the video's `next` answer.
  bool fetchFirstComments(const std::string& videoId, YtComments& out, std::string& error);
  std::string visitor() const;
  void pushList(const std::string& key, const Item& it, size_t cap);

  CacheStore* store_;
  net::Transport* transport_;
  MainQueue* main_;
  bool networkAllowed_;
  Hooks hooks_;
  mutable std::mutex mu_;
  std::string visitor_;  // under mu_
  std::atomic<int64_t> unreachableUntil_{0};  // steady ms
  std::atomic<uint64_t> version_{1};
  bool lastOnline_ = false;
  bool lastOnlineKnown_ = false;
  int64_t routeCheckedAt_ = -100000;
  bool route_ = true;
  std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  TaskPool pool_{3, "mt-youtube"};  // last: its threads stop before the members they use go
};

}  // namespace mt::media
