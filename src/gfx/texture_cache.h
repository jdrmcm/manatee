// GL textures for artwork, kept in memory up to a byte budget. Widgets ask
// for an image every frame they are near the screen; the first ask starts
// a load (disk cache, network, decode, all off this thread). Decoded images
// upload a few per frame so scrolling does not hitch. Loads nobody asked
// for lately get cancelled, and the least recently used textures go first
// when over budget.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>

#include "gfx/gl.h"
#include "media/image_loader.h"

namespace mt {

struct CachedTexture {
  GLuint id = 0;
  int width = 0, height = 0;
  double readyTime = -1;  // when the texture appeared, for fade-in
  bool failed = false;
};

class TextureCache {
 public:
  explicit TextureCache(media::ImageLoader* loader, int64_t budgetBytes = 384ll << 20);
  ~TextureCache();

  // The texture if it is ready (check `id`), else null. Starts or keeps
  // alive the load either way.
  const CachedTexture* get(const media::ImageRequest& r);
  // The load was tried and gave no picture (for a page to fall back to
  // another one). Forgotten 30 s after the last ask.
  bool failed(const media::ImageRequest& r) const;

  // Once per frame, main thread, GL current: uploads finished images within
  // a small time budget, cancels stale loads, evicts. True if a texture
  // became ready.
  bool update(double now);
  double now() const { return now_; }
  bool busy() const { return pendingCount_ > 0 || !ready_.empty(); }
  int64_t bytes() const { return bytes_; }
  void clear();

  // For widgets that draw from the cache without being handed it.
  static TextureCache* instance();
  static void setInstance(TextureCache* c);

 private:
  struct Entry {
    CachedTexture tex;
    bool pending = false;
    int64_t bytes = 0;
    double lastUse = 0;
    std::shared_ptr<std::atomic<bool>> cancel;
  };
  struct Ready {
    std::string key;
    std::shared_ptr<media::DecodedImage> image;
  };
  void upload(Entry& e, const media::DecodedImage& img);

  media::ImageLoader* loader_;
  int64_t budget_;
  int64_t bytes_ = 0;
  std::unordered_map<std::string, Entry> entries_;
  std::deque<Ready> ready_;
  double now_ = 0;
  int pendingCount_ = 0;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace mt
