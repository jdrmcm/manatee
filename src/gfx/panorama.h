// A panorama (scene/environments.h) as a GL texture with its mipmaps.
//
// A worker reads the file, decodes it as a JPEG (scaled down by turbojpeg
// so it is at most kMaxWidth wide) and makes the mipmaps. The main thread
// then uploads it a strip at a time, about kUploadBytes per frame, so no
// frame stalls on a 128 MB texture. On the Steam Frame an 8192x4096
// picture takes 140 to 200 ms to decode and 50 ms for the mipmaps (one
// core), and the texture holds about 180 MB with its mipmaps; only one
// panorama is loaded at a time.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/tasks.h"
#include "gfx/gl.h"

namespace mt {

struct PanoramaImage {
  int width = 0, height = 0;
  // RGBA, top row first; level 0 is the full picture, each next one half
  // the size, down to 1 pixel on the shorter side.
  std::vector<std::vector<uint8_t>> levels;
};

namespace panorama {

constexpr int kMaxWidth = 8192;
// The turbojpeg scale (1, 2, 4 or 8) that brings `width` to at most
// `maxWidth`, or 0 if even an eighth is too wide.
int downscaleFor(int width, int maxWidth);
// Decodes `bytes` (a JPEG, nothing else) and makes the mipmaps. False with
// `error` set for a file that is not a JPEG, is not about 2:1, or is too
// small or too large.
bool decode(const std::string& bytes, int maxWidth, PanoramaImage& out, std::string& error);

}  // namespace panorama

class Panorama {
 public:
  static constexpr size_t kUploadBytes = 8u << 20;

  Panorama();
  ~Panorama();
  Panorama(const Panorama&) = delete;
  Panorama& operator=(const Panorama&) = delete;

  // Starts loading `path`; drops the texture and any load under way.
  void load(const std::string& path);
  // Frees the texture (main thread).
  void clear();
  // Main thread, every frame: uploads the next strip. True while loading.
  bool step();
  // 0 until the whole texture is up.
  GLuint texture() const { return ready_ ? tex_ : 0; }
  int width() const { return width_; }
  bool loading() const { return loading_; }
  bool failed() const { return failed_; }
  const std::string& path() const { return path_; }

 private:
  std::string path_;
  GLuint tex_ = 0;
  int width_ = 0;
  bool ready_ = false, loading_ = false, failed_ = false;
  // Upload progress: the level and the next row.
  int level_ = 0, row_ = 0;
  std::shared_ptr<PanoramaImage> image_;
  // The worker's result for the load numbered `want_`.
  std::mutex mu_;
  uint64_t want_ = 0;
  std::shared_ptr<PanoramaImage> done_;
  bool doneFailed_ = false;
  uint64_t doneFor_ = 0;
  TaskPool pool_{1, "mt-pano"};  // last: its thread stops before the members it uses go
};

}  // namespace mt
