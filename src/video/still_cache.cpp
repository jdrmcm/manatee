#include "video/still_cache.h"

#include <pthread.h>
#include <sys/resource.h>
#include <turbojpeg.h>
#include <unistd.h>

#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>

#include "core/log.h"
#include "media/image_loader.h"

namespace fs = std::filesystem;

namespace mt {

namespace {

constexpr int kNice = 10;
constexpr int kQuality = 88;
constexpr auto kQuitWait = std::chrono::milliseconds(250);
constexpr int kTrimEvery = 64;  // new stills between two looks at the folder's size
// A file that gave no still may be tried again after this long.
constexpr auto kRetry = std::chrono::seconds(60);
constexpr const char* kMark = "manatee-still ";

using Clock = std::chrono::steady_clock;

}  // namespace

// What the worker uses. It holds its own reference, so it can finish a
// blocked read after the cache is gone.
struct StillCache::Shared {
  struct Job {
    std::string key, path, layout;
    Clock::time_point due;
    std::shared_ptr<std::atomic<bool>> cancel;
  };
  std::mutex mu;
  std::condition_variable cv;
  bool stop = false, done = false;
  std::optional<Job> next;
  std::shared_ptr<std::atomic<bool>> current;  // of the last job given
  MainQueue* main = nullptr;                   // null once the cache is gone
  std::function<void(StillInfo)> deliver;      // on the main thread
  Options opts;
};

std::string encodeStill(const VideoStill& s) {
  if (s.width <= 0 || s.height <= 0 || s.rgb.size() != size_t(s.width) * s.height * 3) return {};
  tjhandle tj = tjInitCompress();
  if (!tj) return {};
  unsigned char* buf = nullptr;
  unsigned long size = 0;
  std::string out;
  if (tjCompress2(tj, s.rgb.data(), s.width, s.width * 3, s.height, TJPF_RGB, &buf, &size, TJSAMP_420, kQuality, 0) == 0 &&
      size > 2) {
    char text[96];
    int n = std::snprintf(text, sizeof text, "%s%.3f %d %d", kMark, s.duration, s.videoWidth, s.videoHeight);
    // The comment goes right after the start marker.
    out.assign(reinterpret_cast<char*>(buf), 2);
    out += "\xFF\xFE";
    out += char((n + 2) >> 8);
    out += char((n + 2) & 255);
    out.append(text, size_t(n));
    out.append(reinterpret_cast<char*>(buf) + 2, size - 2);
  }
  tjFree(buf);
  tjDestroy(tj);
  return out;
}

bool readStillHeader(const std::string& file, StillInfo& out) {
  std::ifstream f(file, std::ios::binary);
  char head[128] = {};
  f.read(head, sizeof head - 1);
  if (f.gcount() < 8 || std::string(head, 4) != "\xFF\xD8\xFF\xFE") return false;
  size_t n = size_t((static_cast<unsigned char>(head[4]) << 8) | static_cast<unsigned char>(head[5]));
  if (n < 2 || 4 + n > size_t(f.gcount())) return false;
  std::string text(head + 6, n - 2), mark = kMark;
  if (text.compare(0, mark.size(), mark) != 0) return false;
  return std::sscanf(text.c_str() + mark.size(), "%lf %d %d", &out.duration, &out.videoWidth, &out.videoHeight) == 3;
}

std::string StillCache::keyFor(const std::string& path, int64_t size, int64_t modified, const std::string& layout) {
  // The number goes up when stills are made differently.
  return "still1:" + std::to_string(size) + ":" + std::to_string(modified) + ":" + layout + ":" + path;
}

std::string StillCache::fileFor(const std::string& dir, const std::string& key) {
  char name[24];
  std::snprintf(name, sizeof name, "%016llx", (unsigned long long)media::cacheHash(key));
  return dir + "/" + std::string(name, 2) + "/" + name;
}

StillCache::StillCache(Options o, MainQueue* main) : opts_(std::move(o)), shared_(std::make_shared<Shared>()) {
  shared_->opts = opts_;
  shared_->main = main;
  shared_->deliver = [this, alive = std::weak_ptr<bool>(alive_)](StillInfo info) {
    if (alive.expired()) return;
    if (pending_ == info.key) pending_.clear();
    std::string key = info.key;
    known_[key] = {std::move(info), Clock::now()};
  };
}

StillCache::~StillCache() {
  std::unique_lock<std::mutex> lock(shared_->mu);
  shared_->stop = true;
  shared_->main = nullptr;
  shared_->next.reset();
  if (shared_->current) *shared_->current = true;
  shared_->cv.notify_all();
  if (started_ && !shared_->cv.wait_for(lock, kQuitWait, [this] { return shared_->done; }))
    LOGW("stills: the worker is still busy, going on without it");
}

void StillCache::cancel() {
  if (pending_.empty()) return;
  pending_.clear();
  std::lock_guard<std::mutex> lock(shared_->mu);
  shared_->next.reset();
  if (shared_->current) *shared_->current = true;
  shared_->cv.notify_all();
}

const StillInfo* StillCache::get(const std::string& path, int64_t size, int64_t modified, const std::string& layout) {
  asked_ = true;
  std::string key = keyFor(path, size, modified, layout);
  bool same = key == lastAsked_;
  lastAsked_ = key;
  if (auto it = known_.find(key); it != known_.end()) {
    if (it->second.info.ok || same || Clock::now() - it->second.made < kRetry) {
      if (pending_ != key) cancel();
      return &it->second.info;
    }
    known_.erase(it);
  }
  if (pending_ == key) return nullptr;
  cancel();
  if (!allowed_) return nullptr;
  if (!started_) {
    started_ = true;
    std::thread(run, shared_).detach();
  }
  pending_ = key;
  std::lock_guard<std::mutex> lock(shared_->mu);
  shared_->current = std::make_shared<std::atomic<bool>>(false);
  shared_->next = Shared::Job{key, path, layout, Clock::now() + std::chrono::milliseconds(opts_.dwellMs),
                              shared_->current};
  shared_->cv.notify_all();
  return nullptr;
}

void StillCache::endFrame(bool allowed) {
  allowed_ = allowed;
  if (!asked_ || !allowed) cancel();
  if (!asked_) lastAsked_.clear();
  asked_ = false;
}

void StillCache::run(std::shared_ptr<Shared> s) {
  pthread_setname_np(pthread_self(), "mt-stills");
  // On Linux this is the thread's own priority, and the decoder's threads
  // take it over from this one.
  setpriority(PRIO_PROCESS, id_t(gettid()), kNice);
  const Options& o = s->opts;
  std::error_code ec;
  fs::create_directories(o.dir, ec);
  media::trimDir(o.dir, o.maxBytes);
  int written = 0;

  std::unique_lock<std::mutex> lock(s->mu);
  while (true) {
    s->cv.wait(lock, [&] { return s->stop || s->next; });
    if (s->stop) break;
    Shared::Job job = std::move(*s->next);
    s->next.reset();
    lock.unlock();

    StillInfo info;
    info.key = job.key;
    info.file = fileFor(o.dir, job.key);
    info.ok = readStillHeader(info.file, info);
    if (!info.ok) {
      lock.lock();
      s->cv.wait_until(lock, job.due, [&] { return s->stop || *job.cancel; });
      lock.unlock();
      if (*job.cancel) {
        lock.lock();
        continue;
      }
      VideoStill still;
      std::string error;
      auto start = Clock::now();
      bool made = o.make(job.path, job.layout, *job.cancel, still, error);
      int ms = int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
      info.duration = still.duration;
      info.videoWidth = still.videoWidth;
      info.videoHeight = still.videoHeight;
      if (made) {
        std::string jpeg = encodeStill(still);
        fs::create_directories(fs::path(info.file).parent_path(), ec);
        std::string tmp = info.file + ".tmp";
        std::ofstream f(tmp, std::ios::binary);
        f.write(jpeg.data(), std::streamsize(jpeg.size()));
        f.close();
        if (!jpeg.empty() && f) {
          fs::rename(tmp, info.file, ec);
          info.ok = !ec;
        }
        if (!info.ok) fs::remove(tmp, ec);
        if (info.ok && ++written % kTrimEvery == 0) media::trimDir(o.dir, o.maxBytes);
      }
      lock.lock();
      if (s->stop) break;
      // A job stopped halfway says nothing about the file.
      if (!made && *job.cancel) continue;
      if (made) LOGD("stills: %dx%d made in %d ms", still.width, still.height, ms);
      else LOGD("stills: none after %d ms (%s)", ms, error.c_str());
    } else {
      lock.lock();
    }
    if (s->main) s->main->post([deliver = s->deliver, info = std::move(info)] { deliver(info); });
  }
  s->done = true;
  s->cv.notify_all();
}

}  // namespace mt
