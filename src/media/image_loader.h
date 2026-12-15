// Artwork loading off the render thread: disk cache, then network, then
// decode to RGBA. Results come back on the main thread through MainQueue;
// the GL side (gfx/texture_cache) uploads them.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/tasks.h"
#include "net/http.h"

namespace mt::media {

// One image to fetch. `key` names it in the caches and must change when
// the image changes (it includes the artwork tag and requested size).
// `url` is http(s), file:// or an absolute path.
struct ImageRequest {
  std::string key;
  std::string url;
  std::vector<std::string> headers;
  bool valid() const { return !key.empty() && !url.empty(); }
};

struct DecodedImage {
  int width = 0, height = 0;
  std::vector<uint8_t> rgba;  // straight alpha, top row first
};

// Decodes JPEG, PNG or WebP by content. Null on failure.
std::shared_ptr<DecodedImage> decodeImage(const uint8_t* data, size_t size);

// For folders of cached pictures: the hash a file is named by, and removing
// the oldest files once they take more than `maxBytes`.
uint64_t cacheHash(const std::string& key);
void trimDir(const std::string& dir, int64_t maxBytes);

class ImageLoader {
 public:
  ImageLoader(net::Transport* transport, MainQueue* main, int threads = 4);
  ~ImageLoader();

  // Folder for cached files; created if missing. Trims it to `maxBytes`
  // in the background, oldest first.
  void setDiskDir(const std::string& dir, int64_t maxBytes = 1024ll << 20);

  using Done = std::function<void(std::shared_ptr<DecodedImage>)>;
  // `done` runs on the main thread with the image, or null on failure.
  // Setting `*cancel` drops the job if it has not started.
  void load(const ImageRequest& r, std::shared_ptr<std::atomic<bool>> cancel, Done done);

 private:
  std::string pathFor(const std::string& key) const;

  net::Transport* transport_;
  MainQueue* main_;
  // Transfers in progress, aborted on destruction.
  std::mutex activeMu_;
  std::vector<std::shared_ptr<std::atomic<bool>>> active_;
  mutable std::mutex mu_;
  std::string dir_;
  TaskPool pool_;  // last: its threads stop before the members they use go
};

}  // namespace mt::media
