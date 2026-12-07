#include "gfx/texture_cache.h"

#include <algorithm>
#include <chrono>
#include <vector>

#include "core/log.h"

namespace mt {

namespace {

TextureCache* g_instance = nullptr;
constexpr double kStaleSeconds = 0.75;    // pending loads not asked for this long get cancelled
constexpr double kUploadBudgetMs = 4.0;  // per frame

double nowMs() {
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

TextureCache* TextureCache::instance() { return g_instance; }
void TextureCache::setInstance(TextureCache* c) { g_instance = c; }

TextureCache::TextureCache(media::ImageLoader* loader, int64_t budgetBytes) : loader_(loader), budget_(budgetBytes) {}

TextureCache::~TextureCache() {
  *alive_ = false;
  clear();
  if (g_instance == this) g_instance = nullptr;
}

void TextureCache::clear() {
  for (auto& [k, e] : entries_) {
    if (e.cancel) *e.cancel = true;
    if (e.tex.id) glDeleteTextures(1, &e.tex.id);
  }
  entries_.clear();
  ready_.clear();
  bytes_ = 0;
  pendingCount_ = 0;
}

bool TextureCache::failed(const media::ImageRequest& r) const {
  auto it = entries_.find(r.key);
  return it != entries_.end() && it->second.tex.failed;
}

const CachedTexture* TextureCache::get(const media::ImageRequest& r) {
  if (!r.valid()) return nullptr;
  auto it = entries_.find(r.key);
  if (it != entries_.end()) {
    it->second.lastUse = now_;
    return it->second.tex.id ? &it->second.tex : nullptr;
  }
  Entry& e = entries_[r.key];
  e.pending = true;
  e.lastUse = now_;
  e.cancel = std::make_shared<std::atomic<bool>>(false);
  ++pendingCount_;
  std::weak_ptr<bool> alive = alive_;
  std::string key = r.key;
  loader_->load(r, e.cancel, [this, alive, key](std::shared_ptr<media::DecodedImage> img) {
    auto a = alive.lock();
    if (!a || !*a) return;
    ready_.push_back({key, std::move(img)});
  });
  return nullptr;
}

void TextureCache::upload(Entry& e, const media::DecodedImage& img) {
  int levels = 1;
  for (int s = std::max(img.width, img.height); s > 1; s >>= 1) ++levels;
  levels = std::min(levels, 6);
  glGenTextures(1, &e.tex.id);
  glBindTexture(GL_TEXTURE_2D, e.tex.id);
  glTexStorage2D(GL_TEXTURE_2D, levels, GL_SRGB8_ALPHA8, img.width, img.height);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img.width, img.height, GL_RGBA, GL_UNSIGNED_BYTE, img.rgba.data());
  if (levels > 1) glGenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  e.tex.width = img.width;
  e.tex.height = img.height;
  e.tex.readyTime = now_;
  e.bytes = int64_t(img.width) * img.height * 4 * 4 / 3;
  bytes_ += e.bytes;
}

bool TextureCache::update(double now) {
  now_ = now;
  bool any = false;
  double start = nowMs();
  while (!ready_.empty()) {
    if (any && nowMs() - start > kUploadBudgetMs) break;
    Ready r = std::move(ready_.front());
    ready_.pop_front();
    auto it = entries_.find(r.key);
    if (it == entries_.end() || !it->second.pending) continue;
    Entry& e = it->second;
    e.pending = false;
    --pendingCount_;
    if (!r.image || r.image->width <= 0) {
      e.tex.failed = true;
      any = true;  // pages may show something else in its place
      continue;
    }
    upload(e, *r.image);
    any = true;
  }

  // Cancel loads nobody wants any more, and forget failures after a while
  // so they can be tried again.
  for (auto it = entries_.begin(); it != entries_.end();) {
    Entry& e = it->second;
    bool stale = now_ - e.lastUse > kStaleSeconds;
    if (e.pending && stale) {
      *e.cancel = true;
      --pendingCount_;
      it = entries_.erase(it);
    } else if (e.tex.failed && now_ - e.lastUse > 30) {
      it = entries_.erase(it);
    } else {
      ++it;
    }
  }

  // Over budget: drop least recently used textures not used this frame.
  if (bytes_ > budget_) {
    std::vector<std::pair<double, std::string>> order;
    for (auto& [k, e] : entries_)
      if (e.tex.id && e.lastUse < now_) order.push_back({e.lastUse, k});
    std::sort(order.begin(), order.end());
    for (auto& [t, k] : order) {
      if (bytes_ <= budget_ * 9 / 10) break;
      Entry& e = entries_[k];
      glDeleteTextures(1, &e.tex.id);
      bytes_ -= e.bytes;
      entries_.erase(k);
    }
  }
  return any;
}

}  // namespace mt
