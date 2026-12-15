#include "media/image_loader.h"

#include <png.h>
#include <turbojpeg.h>
#include <webp/decode.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/log.h"

namespace fs = std::filesystem;

namespace mt::media {

namespace {

std::shared_ptr<DecodedImage> decodeJpeg(const uint8_t* data, size_t size) {
#ifndef TJ_NUMINIT
  // TurboJPEG 2 (Debian 13 and older).
  tjhandle tj = tjInitDecompress();
  if (!tj) return nullptr;
  std::shared_ptr<DecodedImage> out;
  int w = 0, h = 0, sub = 0, cs = 0;
  if (tjDecompressHeader3(tj, data, (unsigned long)size, &w, &h, &sub, &cs) == 0 && w > 0 && h > 0 && w <= 8192 &&
      h <= 8192) {
    auto img = std::make_shared<DecodedImage>();
    img->width = w;
    img->height = h;
    img->rgba.resize(size_t(w) * h * 4);
    if (tjDecompress2(tj, data, (unsigned long)size, img->rgba.data(), w, w * 4, h, TJPF_RGBA, 0) == 0) out = img;
  }
  tjDestroy(tj);
  return out;
#else
  tjhandle tj = tj3Init(TJINIT_DECOMPRESS);
  if (!tj) return nullptr;
  std::shared_ptr<DecodedImage> out;
  if (tj3DecompressHeader(tj, data, size) == 0) {
    int w = tj3Get(tj, TJPARAM_JPEGWIDTH), h = tj3Get(tj, TJPARAM_JPEGHEIGHT);
    if (w > 0 && h > 0 && w <= 8192 && h <= 8192) {
      auto img = std::make_shared<DecodedImage>();
      img->width = w;
      img->height = h;
      img->rgba.resize(size_t(w) * h * 4);
      if (tj3Decompress8(tj, data, size, img->rgba.data(), w * 4, TJPF_RGBA) == 0) out = img;
    }
  }
  tj3Destroy(tj);
  return out;
#endif
}

std::shared_ptr<DecodedImage> decodePng(const uint8_t* data, size_t size) {
  png_image img;
  std::memset(&img, 0, sizeof img);
  img.version = PNG_IMAGE_VERSION;
  if (!png_image_begin_read_from_memory(&img, data, size)) return nullptr;
  img.format = PNG_FORMAT_RGBA;
  if (img.width > 8192 || img.height > 8192) {
    png_image_free(&img);
    return nullptr;
  }
  auto out = std::make_shared<DecodedImage>();
  out->width = int(img.width);
  out->height = int(img.height);
  out->rgba.resize(PNG_IMAGE_SIZE(img));
  if (!png_image_finish_read(&img, nullptr, out->rgba.data(), 0, nullptr)) return nullptr;
  return out;
}

std::shared_ptr<DecodedImage> decodeWebp(const uint8_t* data, size_t size) {
  int w = 0, h = 0;
  if (!WebPGetInfo(data, size, &w, &h) || w <= 0 || h <= 0 || w > 8192 || h > 8192) return nullptr;
  auto out = std::make_shared<DecodedImage>();
  out->width = w;
  out->height = h;
  out->rgba.resize(size_t(w) * h * 4);
  if (!WebPDecodeRGBAInto(data, size, out->rgba.data(), out->rgba.size(), w * 4)) return nullptr;
  return out;
}

bool readAll(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return !out.empty();
}

}  // namespace

uint64_t cacheHash(const std::string& s) {
  uint64_t h = 1469598103934665603ull;
  for (char c : s) {
    h ^= uint8_t(c);
    h *= 1099511628211ull;
  }
  return h;
}

void trimDir(const std::string& dir, int64_t maxBytes) {
  std::error_code ec;
  struct Entry {
    fs::path path;
    fs::file_time_type time;
    int64_t size;
  };
  std::vector<Entry> files;
  int64_t total = 0;
  for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    int64_t sz = int64_t(it->file_size(ec));
    files.push_back({it->path(), it->last_write_time(ec), sz});
    total += sz;
  }
  if (total <= maxBytes) return;
  std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) { return a.time < b.time; });
  for (auto& f : files) {
    if (total <= maxBytes * 8 / 10) break;
    fs::remove(f.path, ec);
    total -= f.size;
  }
}

std::shared_ptr<DecodedImage> decodeImage(const uint8_t* d, size_t n) {
  if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8) return decodeJpeg(d, n);
  if (n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') return decodePng(d, n);
  if (n >= 12 && std::memcmp(d, "RIFF", 4) == 0 && std::memcmp(d + 8, "WEBP", 4) == 0) return decodeWebp(d, n);
  return nullptr;
}

ImageLoader::ImageLoader(net::Transport* transport, MainQueue* main, int threads)
    : transport_(transport), main_(main), pool_(threads, "mt-images") {}

ImageLoader::~ImageLoader() {
  pool_.clear();
  std::lock_guard<std::mutex> lock(activeMu_);
  for (auto& c : active_) *c = true;
}

void ImageLoader::setDiskDir(const std::string& dir, int64_t maxBytes) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    dir_ = dir;
  }
  std::error_code ec;
  fs::create_directories(dir, ec);
  pool_.post([dir, maxBytes] { trimDir(dir, maxBytes); });
}

std::string ImageLoader::pathFor(const std::string& key) const {
  std::lock_guard<std::mutex> lock(mu_);
  if (dir_.empty()) return {};
  char name[24];
  std::snprintf(name, sizeof name, "%016llx", (unsigned long long)cacheHash(key));
  return dir_ + "/" + std::string(name, 2) + "/" + name;
}

void ImageLoader::load(const ImageRequest& r, std::shared_ptr<std::atomic<bool>> cancel, Done done) {
  pool_.post(
      [this, r, cancel, done = std::move(done)] {
        auto finish = [&](std::shared_ptr<DecodedImage> img) {
          main_->post([done, img] { done(img); });
        };
        if (cancel && cancel->load()) return finish(nullptr);
        std::string bytes;
        bool local = r.url.rfind("file://", 0) == 0 || (!r.url.empty() && r.url[0] == '/');
        std::string cachePath = local ? std::string() : pathFor(r.key);
        if (local) {
          readAll(r.url.rfind("file://", 0) == 0 ? r.url.substr(7) : r.url, bytes);
        } else if (!cachePath.empty() && readAll(cachePath, bytes)) {
          // Disk hit.
        } else {
          net::Request req;
          req.url = r.url;
          req.headers = r.headers;
          req.timeoutMs = 20000;
          req.cancel = cancel ? cancel : std::make_shared<std::atomic<bool>>(false);
          {
            std::lock_guard<std::mutex> lock(activeMu_);
            active_.push_back(req.cancel);
          }
          net::Response res = transport_->send(req);
          {
            std::lock_guard<std::mutex> lock(activeMu_);
            active_.erase(std::find(active_.begin(), active_.end(), req.cancel));
          }
          if (!res.ok()) return finish(nullptr);
          bytes = std::move(res.body);
          if (!cachePath.empty()) {
            std::error_code ec;
            fs::create_directories(fs::path(cachePath).parent_path(), ec);
            std::string tmp = cachePath + ".tmp";
            {
              std::ofstream f(tmp, std::ios::binary);
              f.write(bytes.data(), std::streamsize(bytes.size()));
            }
            fs::rename(tmp, cachePath, ec);
          }
        }
        if (bytes.empty()) return finish(nullptr);
        auto img = decodeImage(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
        if (!img) LOGD("image did not decode (%zu bytes)", bytes.size());
        finish(img);
      },
      true);
}

}  // namespace mt::media
