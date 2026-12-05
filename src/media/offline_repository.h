// Repository over the downloads alone: the same home, library, detail,
// season and episode answers as the server gives, built from what is on
// disk. Shows list only the episodes that were downloaded. Continue
// Watching and Next Up come from local progress.
#pragma once

#include "media/downloads.h"
#include "media/repository.h"
#include "media/sync.h"

namespace mt::media {

class OfflineRepository : public Repository {
 public:
  static constexpr const char* kMovies = "offline:movies";
  static constexpr const char* kShows = "offline:shows";

  OfflineRepository(DownloadManager* downloads, LocalStates* states, MainQueue* main);
  ~OfflineRepository() override;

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
  void reportStart(const Playable& p, double position, bool paused) override {}
  void reportProgress(const Playable& p, double position, bool paused) override;
  void reportStop(const Playable& p, double position) override;
  void setPlayed(const std::string& itemId, bool played, Callback<UserState> cb) override;
  void savePosition(const Playable& p, double position) override;
  uint64_t userDataVersion() const override { return states_->version() + downloads_->libraryVersion(); }
  bool reachable() const override { return false; }
  bool offline() const override { return true; }

 private:
  template <class T>
  void deliver(const Callback<T>& cb, Result<T> r);

  DownloadManager* downloads_;
  LocalStates* states_;
  MainQueue* main_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace mt::media
