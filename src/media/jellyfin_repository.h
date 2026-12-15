// Repository backed by a Jellyfin server, with every answer kept in the
// local store. Also the sign-in calls (server check, Quick Connect).
#pragma once

#include <atomic>
#include <memory>
#include <string>

#include "core/tasks.h"
#include "media/cache_store.h"
#include "media/repository.h"
#include "media/server_address.h"
#include "media/session.h"
#include "net/http.h"

namespace mt::media {

class JellyfinRepository : public Repository {
 public:
  // `store` may be closed (no caching). `transport` and `main` must outlive
  // the repository.
  // `base` holds the main and local addresses (see server_address.h);
  // null: the session's main address only.
  JellyfinRepository(Session session, CacheStore* store, net::Transport* transport, MainQueue* main,
                     int threads = 6, std::shared_ptr<ServerBase> base = nullptr);
  ~JellyfinRepository() override;

  const Session& session() const { return session_; }
  // The address requests, artwork and streams use now.
  std::string baseUrl() const { return base_->url(); }
  // Worker thread: a request to this address got no answer.
  std::function<void(const std::string&)> onNetError;
  // Main thread, when a report is made: what remote controls read
  // (media/jellyfin_remote.h). Unset: plain reports.
  std::function<PlayerReport(const Playable&)> playerReport;
  // Report thread, once the stop report for `itemId` got an answer (or
  // none: `ok` false).
  std::function<void(const std::string& itemId, bool ok)> onStopReported;
  // Requests queued or running.
  bool busy() const { return !pool_.idle() || !reports_.idle(); }
  // Waits up to `ms` for queued reports to go out (before quitting).
  void flush(int ms);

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
  ImageRequest image(const ImageRef& ref, int maxWidth) const override;
  ImageRequest trickplayTile(const Playable& p, int tile) const override;
  void reportStart(const Playable& p, double position, bool paused) override;
  void reportProgress(const Playable& p, double position, bool paused) override;
  void reportStop(const Playable& p, double position) override;
  void setPlayed(const std::string& itemId, bool played, Callback<UserState> cb) override;
  void languages(const std::string& libraryId, Callback<LibraryLanguages> cb) override;
  void similar(const Item& item, Callback<std::vector<Item>> cb) override;
  void extras(const Item& item, Callback<std::vector<Item>> cb) override;
  void collection(const Item& item, Callback<Row> cb) override;
  void person(const Person& p, Callback<Item> cb) override;
  void personItems(const Item& person, Callback<std::vector<Item>> cb) override;
  void downloadSize(const Item& item, Callback<int64_t> cb) override;
  // The library an item is in (stored after the first lookup). Blocking:
  // worker threads only.
  std::string libraryOf(const Item& item);
  uint64_t userDataVersion() const override { return userDataVersion_; }
  bool reachable() const override { return reachable_; }

  static constexpr const char* kVersion = "0.2.0";

 private:
  net::Response get(const std::string& path, int timeoutMs = 15000);
  net::Response post(const std::string& path, const std::string& body);
  // Sends to the address in use; with no answer from it, once more to the
  // other one if the keeper moved.
  net::Response send(net::Request r, const std::string& path);
  // Store-then-network for one GET. `parse` turns the response JSON text
  // into T; `ser`/`deser` move T in and out of the store.
  template <class T>
  void cachedGet(const std::string& key, const std::string& path, std::function<bool(const std::string&, T&)> parse,
                 Callback<T> cb);
  template <class T>
  void deliver(const Callback<T>& cb, Result<T> r);
  // Store-then-network where `fetch` (a worker thread) makes the answer
  // from several requests.
  template <class T>
  void cachedFetch(const std::string& key, std::function<bool(T&)> fetch, Callback<T> cb);
  void markReachable(const net::Response& r);

  Session session_;
  std::shared_ptr<ServerBase> base_;
  std::string authHeader_;
  CacheStore* store_;
  net::Transport* transport_;
  MainQueue* main_;
  std::atomic<uint64_t> userDataVersion_{1};
  std::atomic<bool> reachable_{true};
  // Set on destruction: aborts transfers in progress.
  std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  mutable TaskPool pool_;  // last: its threads stop before the members they use go
  // Playback reports go out one at a time, in order. A progress report the
  // server took after the stop would start the session again, and with it
  // the server's own clock (see media/sync.h).
  TaskPool reports_{1, "mt-jf-report"};
};

// Sign-in steps, blocking; run them off the main thread.
struct ServerInfo {
  bool ok = false;
  std::string url;  // normalized, the one that answered
  std::string id, name, version;
  std::string error;
};
ServerInfo probeServer(net::Transport& t, const std::string& typedUrl);

struct QuickConnectStart {
  bool ok = false;
  std::string code, secret, error;
};
QuickConnectStart quickConnectInitiate(net::Transport& t, const std::string& serverUrl, const std::string& deviceId);
// 1 approved, 0 still waiting, -1 failed or expired.
int quickConnectPoll(net::Transport& t, const std::string& serverUrl, const std::string& deviceId,
                     const std::string& secret);
// Turns an approved secret into a session.
bool quickConnectFinish(net::Transport& t, const ServerInfo& server, const std::string& deviceId,
                        const std::string& secret, Session& out, std::string& error);

}  // namespace mt::media
