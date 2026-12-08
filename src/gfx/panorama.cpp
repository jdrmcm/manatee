#include "gfx/panorama.h"

#include <turbojpeg.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/log.h"
#include "scene/environments.h"

namespace mt {

namespace panorama {

int downscaleFor(int width, int maxWidth) {
  for (int d : {1, 2, 4, 8})
    if ((width + d - 1) / d <= maxWidth) return d;
  return 0;
}

bool decode(const std::string& bytes, int maxWidth, PanoramaImage& out, std::string& error) {
  const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
  if (bytes.size() < 4 || data[0] != 0xFF || data[1] != 0xD8) {
    error = "not a JPEG";
    return false;
  }
  tjhandle h = tjInitDecompress();
  if (!h) {
    error = "no decoder";
    return false;
  }
  int w = 0, hh = 0, sub = 0, cs = 0;
  if (tjDecompressHeader3(h, data, (unsigned long)bytes.size(), &w, &hh, &sub, &cs) != 0) {
    tjDestroy(h);
    error = "not a JPEG";
    return false;
  }
  // Equirectangular is 2:1; allow a little either way.
  float aspect = hh > 0 ? float(w) / float(hh) : 0;
  int d = downscaleFor(w, maxWidth);
  if (w < 256 || hh < 128 || aspect < 1.9f || aspect > 2.1f || d == 0 || hh > 32768) {
    tjDestroy(h);
    error = "not a 2:1 panorama of a usable size";
    return false;
  }
  int sw = (w + d - 1) / d, sh = (hh + d - 1) / d;
  std::vector<uint8_t> px(size_t(sw) * sh * 4);
  int r = tjDecompress2(h, data, (unsigned long)bytes.size(), px.data(), sw, 0, sh, TJPF_RGBX, TJFLAG_FASTDCT);
  tjDestroy(h);
  if (r != 0) {
    error = "could not decode it";
    return false;
  }
  out.width = sw;
  out.height = sh;
  out.levels.clear();
  out.levels.push_back(std::move(px));
  // Mipmaps, a box filter at a time, down to one pixel on the shorter side.
  int cw = sw, ch = sh;
  while (cw > 1 && ch > 1) {
    int nw = std::max(1, cw / 2), nh = std::max(1, ch / 2);
    const std::vector<uint8_t>& src = out.levels.back();
    std::vector<uint8_t> next(size_t(nw) * nh * 4);
    for (int y = 0; y < nh; ++y) {
      const uint8_t* a = &src[size_t(2 * y) * cw * 4];
      const uint8_t* b = &src[size_t(std::min(2 * y + 1, ch - 1)) * cw * 4];
      uint8_t* o = &next[size_t(y) * nw * 4];
      for (int x = 0; x < nw; ++x) {
        int x0 = 2 * x * 4, x1 = std::min(2 * x + 1, cw - 1) * 4;
        for (int c = 0; c < 4; ++c) o[x * 4 + c] = uint8_t((a[x0 + c] + a[x1 + c] + b[x0 + c] + b[x1 + c] + 2) / 4);
      }
    }
    out.levels.push_back(std::move(next));
    cw = nw;
    ch = nh;
  }
  return true;
}

}  // namespace panorama

Panorama::Panorama() = default;

Panorama::~Panorama() {
  pool_.clear();
  pool_.waitIdle(5000);
  clear();
}

void Panorama::clear() {
  if (tex_) glDeleteTextures(1, &tex_);
  tex_ = 0;
  ready_ = loading_ = failed_ = false;
  image_.reset();
  path_.clear();
  std::lock_guard<std::mutex> lock(mu_);
  ++want_;  // a load still running is dropped when it finishes
  done_.reset();
}

void Panorama::load(const std::string& path) {
  clear();
  path_ = path;
  loading_ = true;
  uint64_t n;
  {
    std::lock_guard<std::mutex> lock(mu_);
    n = ++want_;
  }
  pool_.clear();
  pool_.post([this, path, n] {
    auto img = std::make_shared<PanoramaImage>();
    std::string error;
    bool ok = false;
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    if (ec || (long long)size > kMaxPanoramaBytes) {
      error = "missing or too large";
    } else {
      std::ifstream f(path, std::ios::binary);
      std::stringstream ss;
      ss << f.rdbuf();
      double t0 = uptimeMs();
      ok = panorama::decode(ss.str(), panorama::kMaxWidth, *img, error);
      if (ok) LOGI("environment: panorama %dx%d decoded in %.0f ms", img->width, img->height, uptimeMs() - t0);
    }
    if (!ok) LOGW("environment: panorama not usable (%s)", error.c_str());
    std::lock_guard<std::mutex> lock(mu_);
    if (n != want_) return;
    done_ = ok ? img : nullptr;
    doneFailed_ = !ok;
    doneFor_ = n;
  });
}

bool Panorama::step() {
  if (!loading_) return false;
  if (!image_) {
    std::lock_guard<std::mutex> lock(mu_);
    if (doneFor_ != want_ || (!done_ && !doneFailed_)) return true;
    if (doneFailed_) {
      doneFailed_ = false;
      loading_ = false;
      failed_ = true;
      return false;
    }
    image_ = std::move(done_);
    level_ = row_ = 0;
    glGenTextures(1, &tex_);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexStorage2D(GL_TEXTURE_2D, GLsizei(image_->levels.size()), GL_SRGB8_ALPHA8, image_->width, image_->height);
    width_ = image_->width;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
  // The next strips, up to the budget for this frame.
  glBindTexture(GL_TEXTURE_2D, tex_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  size_t budget = kUploadBytes;
  while (level_ < int(image_->levels.size()) && budget > 0) {
    int lw = std::max(1, image_->width >> level_), lh = std::max(1, image_->height >> level_);
    size_t rowBytes = size_t(lw) * 4;
    int rows = std::max(1, int(budget / rowBytes));
    rows = std::min(rows, lh - row_);
    glTexSubImage2D(GL_TEXTURE_2D, level_, 0, row_, lw, rows, GL_RGBA, GL_UNSIGNED_BYTE,
                    image_->levels[size_t(level_)].data() + size_t(row_) * rowBytes);
    budget -= std::min(budget, size_t(rows) * rowBytes);
    row_ += rows;
    if (row_ >= lh) {
      ++level_;
      row_ = 0;
    }
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  if (level_ < int(image_->levels.size())) return true;
  image_.reset();
  loading_ = false;
  ready_ = true;
  return false;
}

}  // namespace mt
