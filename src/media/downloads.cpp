#include "media/downloads.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "media/jellyfin_api.h"
#include "media/media_url.h"

namespace fs = std::filesystem;

namespace mt::media {

using nlohmann::json;

namespace {

constexpr int64_t kSyncEvery = 32ll << 20;  // bytes between fdatasync
constexpr double kNotifyEvery = 0.5;        // seconds between progress wakeups

int64_t unixNow() { return int64_t(std::time(nullptr)); }

double steadyNow() {
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
}

const char* imageType(ImageKind k) {
  switch (k) {
    case ImageKind::Primary: return "Primary";
    case ImageKind::Backdrop: return "Backdrop";
    case ImageKind::Thumb: return "Thumb";
    case ImageKind::Logo: return "Logo";
    case ImageKind::Chapter: return "Chapter";
  }
  return "Primary";
}

// Widths stored offline: a little above the largest the pages draw.
int artWidth(ImageKind k, bool person) {
  if (person) return 240;
  switch (k) {
    case ImageKind::Primary: return 720;
    case ImageKind::Backdrop: return 1920;
    case ImageKind::Thumb: return 960;
    case ImageKind::Logo: return 800;
    case ImageKind::Chapter: return 480;
  }
  return 720;
}

std::string safe(const std::string& s) {
  std::string out;
  for (char c : s) out += std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' ? c : '_';
  return out;
}

std::string subtitleExt(const std::string& codec) {
  if (codec == "subrip" || codec == "srt") return "srt";
  if (codec == "ass" || codec == "ssa" || codec == "vtt") return codec;
  if (codec == "webvtt") return "vtt";
  return codec.empty() ? "srt" : safe(codec);
}

std::string containerExt(const std::string& c) {
  std::string first = c.substr(0, c.find(','));
  return first.empty() ? "mkv" : safe(first);
}

bool writeFileAtomic(const std::string& path, const std::string& bytes) {
  std::error_code ec;
  fs::create_directories(fs::path(path).parent_path(), ec);
  std::string tmp = path + ".tmp";
  int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) return false;
  size_t off = 0;
  while (off < bytes.size()) {
    ssize_t n = ::write(fd, bytes.data() + off, bytes.size() - off);
    if (n < 0) {
      if (errno == EINTR) continue;
      ::close(fd);
      ::unlink(tmp.c_str());
      return false;
    }
    off += size_t(n);
  }
  ::fdatasync(fd);
  ::close(fd);
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}

void syncDir(const std::string& dir) {
  int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd >= 0) {
    ::fsync(fd);
    ::close(fd);
  }
}

// Artwork an item's offline pages show.
bool viaYtdlp(const DownloadRow& r) { return r.source.rfind("ytdlp", 0) == 0; }

std::vector<std::pair<ImageRef, bool>> artRefs(const Item& it) {
  std::vector<std::pair<ImageRef, bool>> out;
  for (const ImageRef* r : {&it.primary, &it.backdrop, &it.thumb, &it.logo, &it.seriesPrimary, &it.channelThumb})
    if (r->valid()) out.push_back({*r, false});
  int cast = 0;
  for (auto& p : it.people)
    if ((p.type == "Actor" || p.type == "GuestStar") && p.image.valid() && cast++ < 30) out.push_back({p.image, true});
  return out;
}

int64_t fileSize(const std::string& path) {
  std::error_code ec;
  auto n = fs::file_size(path, ec);
  return ec ? -1 : int64_t(n);
}

}  // namespace

struct DownloadManager::Job {
  DownloadRow row;
  bool running = false;
  bool pauseReq = false, removeReq = false;
  bool moveReq = false;  // the server address changed: start again there
  std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
  std::atomic<int64_t> live{0};  // bytes of the media file so far
  std::atomic<double> rate{0};
  double retryAt = 0;  // steady seconds
  int attempts = 0;
};

std::string DownloadManager::artName(const ImageRef& r) {
  // Web artwork has its address as the tag: long ones become a hash, so
  // the name stays within file name limits.
  std::string tag = r.tag.size() > 96 ? directItemId(r.tag).substr(8) : r.tag;
  return safe(r.itemId) + "-" + imageType(r.kind) + "-" + std::to_string(r.index) + "-" + safe(tag) + ".img";
}

DownloadManager::DownloadManager(CacheStore* store, net::Transport* transport, MainQueue* main, VolumeList* volumes,
                                 std::string artDir, std::string folderPrefix, int concurrency)
    : store_(store),
      transport_(transport),
      main_(main),
      volumes_(volumes),
      artDir_(std::move(artDir)),
      prefix_(std::move(folderPrefix)),
      concurrency_(std::max(1, concurrency)),
      pool_(std::max(1, concurrency), "mt-download") {
  std::error_code ec;
  fs::create_directories(artDir_, ec);
  refreshVolumes();
  load();
  wakeFd_ = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  control_ = std::thread([this] { control(); });
}

DownloadManager::~DownloadManager() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    stopping_ = true;
    *alive_ = false;
    // Running transfers stop and keep their part files; they resume on the
    // next start.
    for (auto& [id, j] : jobs_)
      if (j->running) *j->cancel = true;
  }
  kick();
  if (control_.joinable()) control_.join();
  if (wakeFd_ >= 0) ::close(wakeFd_);
  pool_.waitIdle(5000);
}

void DownloadManager::load() {
  std::lock_guard<std::mutex> lock(mu_);
  for (auto& r : offline_store::loadDownloads(*store_)) {
    auto j = std::make_shared<Job>();
    j->row = std::move(r);
    // Killed while downloading: it goes back in the queue.
    if (j->row.state == DownloadState::Downloading) j->row.state = DownloadState::Queued;
    j->live = j->row.done;
    nextOrder_ = std::max(nextOrder_, j->row.order + 1);
    jobs_[j->row.itemId] = j;
  }
  for (auto& m : offline_store::loadMeta(*store_)) meta_[m.id] = m;
}

void DownloadManager::setServer(const Server& s) {
  std::lock_guard<std::mutex> lock(mu_);
  bool moved = s.valid() && server_.valid() && s.url != server_.url;
  server_ = s;
  if (s.valid())
    for (auto& [id, j] : jobs_) {
      j->retryAt = 0;  // back online: try now
      if (moved && j->running) {
        j->moveReq = true;
        *j->cancel = true;
      }
    }
  pump();
}

void DownloadManager::setWebAllowed(bool allowed) {
  std::lock_guard<std::mutex> lock(mu_);
  webAllowed_ = allowed;
  pump();
}

void DownloadManager::setWebSource(WebSource* s) {
  std::lock_guard<std::mutex> lock(mu_);
  web_ = s;
  pump();
}

bool DownloadManager::canRun(const Job& j) const {
  if (j.row.source.empty()) return server_.valid();
  return webAllowed_ && (j.row.source == "direct" || web_);
}

void DownloadManager::setVolume(const std::string& id) {
  std::lock_guard<std::mutex> lock(mu_);
  volume_ = id.empty() ? VolumeList::kInternal : id;
}

std::string DownloadManager::volume() const {
  std::lock_guard<std::mutex> lock(mu_);
  return volume_;
}

void DownloadManager::refreshVolumes() {
  std::map<std::string, Volume> m;
  for (auto& v : volumes_->list()) m[v.id] = v;
  bool changed;
  {
    std::lock_guard<std::mutex> lock(mu_);
    changed = m.size() != mounted_.size();
    for (auto& [id, v] : m) changed |= !mounted_.count(id) || mounted_[id].path != v.path;
    mounted_ = std::move(m);
    if (changed) {
      ++libraryVersion_;
      pump();
    }
  }
  if (changed) bump();
}

bool DownloadManager::volumeMounted(const std::string& id) const {
  std::lock_guard<std::mutex> lock(mu_);
  return mounted_.count(id) != 0;
}

void DownloadManager::bump(bool throttle) {
  ++version_;
  // Wake the main loop so views redraw; progress at most twice a second.
  if (throttle) {
    int64_t now = int64_t(steadyNow() * 1000);
    if (now - lastNotify_ < int64_t(kNotifyEvery * 1000)) return;
    lastNotify_ = now;
  }
  if (!notifyPending_.exchange(true)) {
    std::weak_ptr<bool> alive = alive_;
    main_->post([this, alive] {
      if (auto a = alive.lock(); a && *a) notifyPending_ = false;
    });
  }
}

void DownloadManager::save(const DownloadRow& r) {
  io_.post([this, r] { offline_store::saveDownload(*store_, r); });
}

void DownloadManager::kick() {
  if (wakeFd_ >= 0) {
    uint64_t one = 1;
    [[maybe_unused]] ssize_t n = ::write(wakeFd_, &one, sizeof one);
  }
}

// Waits for the earliest retry, a kick, or a change in the mount table.
void DownloadManager::control() {
  int mountsFd = std::getenv("MATINEE_MOUNTS") ? -1 : ::open("/proc/self/mounts", O_RDONLY | O_CLOEXEC);
  while (true) {
    int timeoutMs = -1;
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (stopping_) break;
      double now = steadyNow(), next = 0;
      for (auto& [id, j] : jobs_) {
        if (j->row.state != DownloadState::Queued || j->running || !canRun(*j)) continue;
        double at = std::max(j->retryAt, viaYtdlp(j->row) ? ytdlpNextAt_ : 0.0);
        if (at > now) next = next == 0 ? at : std::min(next, at);
      }
      if (next > 0) timeoutMs = int(std::ceil((next - now) * 1000)) + 5;
    }
    pollfd fds[2] = {{wakeFd_, POLLIN, 0}, {mountsFd, POLLPRI, 0}};
    int n = ::poll(fds, mountsFd >= 0 ? 2 : 1, timeoutMs);
    if (n > 0 && (fds[0].revents & POLLIN)) {
      uint64_t v;
      [[maybe_unused]] ssize_t r = ::read(wakeFd_, &v, sizeof v);
    }
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (stopping_) break;
    }
    if (n > 0 && mountsFd >= 0 && (fds[1].revents & (POLLPRI | POLLERR))) {
      LOGI("mount table changed");
      refreshVolumes();
    }
    std::lock_guard<std::mutex> lock(mu_);
    pump(true);
  }
  if (mountsFd >= 0) ::close(mountsFd);
}

void DownloadManager::pump(bool fromControl) {
  if (stopping_) return;
  double now = steadyNow();
  std::vector<std::shared_ptr<Job>> order;
  bool ytdlpRunning = false;
  for (auto& [id, j] : jobs_) {
    order.push_back(j);
    ytdlpRunning |= j->running && viaYtdlp(j->row);
  }
  std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a->row.order < b->row.order; });
  bool retryLater = false;
  for (auto& j : order) {
    if (running_ >= concurrency_) break;
    if (j->running || j->row.state != DownloadState::Queued || !canRun(*j)) continue;
    if (j->retryAt > now) {
      retryLater = true;
      continue;
    }
    if (!mounted_.count(j->row.volume)) continue;  // card out: wait for it
    if (viaYtdlp(j->row)) {
      // One at a time, with a pause after each.
      if (ytdlpRunning) continue;
      if (ytdlpNextAt_ > now) {
        retryLater = true;
        continue;
      }
      ytdlpRunning = true;
    }
    j->running = true;
    j->pauseReq = j->removeReq = false;
    *j->cancel = false;
    j->row.state = DownloadState::Downloading;
    j->row.error.clear();
    ++running_;
    pool_.post([this, j] { run(j); });
  }
  // The control thread works out when to look again; anyone else wakes it.
  if (retryLater && !fromControl) kick();
}

// ---------------------------------------------------------------- adding

void DownloadManager::add(const Item& item, int maxHeight) {
  if (item.kind == ItemKind::Series || item.kind == ItemKind::Season) {
    Item copy = item;
    io_.post([this, copy] { addGroup(copy); });
    return;
  }
  if (!isPlayable(item) && !isWebId(item.id)) return;
  addOne(item, maxHeight);
}

void DownloadManager::addOne(const Item& item, int maxHeight) {
  std::string ytdlpSource = maxHeight > 0 ? "ytdlp:" + std::to_string(maxHeight) : std::string("ytdlp");
  {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = jobs_.find(item.id);
    if (it != jobs_.end()) {
      Job& j = *it->second;
      // Failed or paused: try again.
      if (j.row.state == DownloadState::Failed || j.row.state == DownloadState::Paused) {
        if (viaYtdlp(j.row) && maxHeight > 0) j.row.source = ytdlpSource;
        j.row.state = DownloadState::Queued;
        j.row.error.clear();
        j.retryAt = 0;
        j.attempts = 0;
        save(j.row);
        pump();
      }
    } else {
      auto j = std::make_shared<Job>();
      DownloadRow& r = j->row;
      r.itemId = item.id;
      r.kind = item.kind;
      r.seriesId = item.seriesId;
      r.seasonId = item.seasonId;
      r.state = DownloadState::Queued;
      r.volume = volume_;
      r.added = unixNow();
      r.order = nextOrder_++;
      // A folder of its own: removing an earlier copy of the same item
      // (still finishing in the background) never touches this one.
      std::string name = safe(item.id) + "." + std::to_string(r.order);
      r.folder = prefix_.empty() ? name : prefix_ + "/" + name;
      r.item = item;
      if (!item.sources.empty()) r.total = item.sources[0].size;
      if (isWebId(item.id)) {
        r.source = item.id.rfind("web:url:", 0) == 0 ? "direct" : ytdlpSource;
        r.sourceUrl = item.webUrl;
      }
      jobs_[item.id] = j;
      save(r);
      pump();
    }
  }
  bump();
}

void DownloadManager::addGroup(const Item& group) {
  Server srv;
  {
    std::lock_guard<std::mutex> lock(mu_);
    srv = server_;
  }
  if (!srv.valid()) return;
  std::string seriesId = group.kind == ItemKind::Series ? group.id : group.seriesId;
  std::string path = "/Shows/" + seriesId + "/Episodes?userId=" + srv.userId + "&isMissing=false&fields=" +
                     jf::kDetailFields;
  if (group.kind == ItemKind::Season) path += "&seasonId=" + group.id;
  net::Request r;
  r.url = srv.url + path;
  r.headers = {srv.authHeader, "Accept: application/json"};
  r.timeoutMs = 30000;
  net::Response res = transport_->send(r);
  if (!res.ok()) {
    LOGW("could not list episodes to download (%d %s)", res.status, res.error.c_str());
    return;
  }
  json j = json::parse(res.body, nullptr, false);
  if (j.is_discarded()) return;
  int added = 0;
  for (auto& ep : jf::parseItems(j)) {
    if (ep.kind != ItemKind::Episode || ep.sources.empty()) continue;
    addOne(ep);
    ++added;
  }
  LOGI("queued %d episodes", added);
}

// ---------------------------------------------------------------- control

void DownloadManager::pause(const Item& item, bool pause) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& [id, j] : jobs_) {
      bool match = id == item.id || (item.kind == ItemKind::Series && j->row.seriesId == item.id) ||
                   (item.kind == ItemKind::Season && j->row.seasonId == item.id);
      if (!match && !item.id.empty()) continue;  // an empty id means every download
      DownloadRow& r = j->row;
      if (pause && (r.state == DownloadState::Queued || r.state == DownloadState::Downloading)) {
        if (j->running) {
          j->pauseReq = true;
          *j->cancel = true;
        } else {
          r.state = DownloadState::Paused;
          save(r);
        }
      } else if (!pause && (r.state == DownloadState::Paused || r.state == DownloadState::Failed)) {
        r.state = DownloadState::Queued;
        r.error.clear();
        j->retryAt = 0;
        j->attempts = 0;
        save(r);
      }
    }
    pump();
  }
  bump();
}

void DownloadManager::remove(const Item& item) {
  std::vector<DownloadRow> gone;
  {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto it = jobs_.begin(); it != jobs_.end();) {
      Job& j = *it->second;
      bool match = it->first == item.id || (item.kind == ItemKind::Series && j.row.seriesId == item.id) ||
                   (item.kind == ItemKind::Season && j.row.seasonId == item.id);
      if (!match) {
        ++it;
        continue;
      }
      if (j.running) {
        // The worker deletes it when the transfer stops.
        j.removeReq = true;
        *j.cancel = true;
        it = jobs_.erase(it);
        continue;
      }
      gone.push_back(j.row);
      it = jobs_.erase(it);
    }
  }
  for (auto& r : gone) finishRemove(r);
  ++libraryVersion_;
  bump();
}

int DownloadManager::removeIf(const std::function<bool(const DownloadEntry&)>& pred) {
  std::vector<Item> items;
  {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& [id, j] : jobs_)
      if (pred(entryOf(*j))) items.push_back(j->row.item);
  }
  for (auto& it : items) {
    Item one;
    one.id = it.id;
    one.kind = ItemKind::Movie;
    remove(one);
  }
  return int(items.size());
}

void DownloadManager::finishRemove(const DownloadRow& row) {
  io_.post([this, row] {
    {
      // Re-added since: the row belongs to the new download now.
      std::lock_guard<std::mutex> lock(mu_);
      if (!jobs_.count(row.itemId)) offline_store::eraseDownload(*store_, row.itemId);
    }
    std::string path;
    {
      std::lock_guard<std::mutex> lock(mu_);
      auto it = mounted_.find(row.volume);
      if (it != mounted_.end()) path = it->second.path + "/" + row.folder;
    }
    // A card that is out keeps its files; nothing else is touched.
    if (!path.empty() && !row.folder.empty()) {
      std::error_code ec;
      fs::remove_all(path, ec);
    }
    collectGarbage();
  });
}

// Drops show metadata and artwork nothing refers to any more.
void DownloadManager::collectGarbage() {
  std::set<std::string> art, keepMeta;
  std::vector<std::string> dropMeta;
  {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& [id, j] : jobs_) {
      for (auto& [ref, person] : artRefs(j->row.item)) art.insert(artName(ref));
      keepMeta.insert(j->row.seriesId);
      keepMeta.insert(j->row.seasonId);
    }
    for (auto it = meta_.begin(); it != meta_.end();) {
      if (keepMeta.count(it->first)) {
        for (auto& [ref, person] : artRefs(it->second)) art.insert(artName(ref));
        ++it;
      } else {
        dropMeta.push_back(it->first);
        it = meta_.erase(it);
      }
    }
  }
  for (auto& id : dropMeta) offline_store::eraseMeta(*store_, id);
  std::error_code ec;
  for (auto it = fs::directory_iterator(artDir_, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    std::string name = it->path().filename().string();
    if (!art.count(name)) fs::remove(it->path(), ec);
  }
}

// ---------------------------------------------------------------- queries

DownloadState DownloadManager::shownState(const Job& j) const {
  if (j.row.state == DownloadState::Done && !mounted_.count(j.row.volume)) return DownloadState::Unavailable;
  return j.row.state;
}

DownloadEntry DownloadManager::entryOf(const Job& j) const {
  DownloadEntry e;
  e.item = j.row.item;
  e.state = shownState(j);
  e.error = j.row.error;
  e.total = j.row.total;
  e.done = j.row.state == DownloadState::Done ? j.row.total : j.live.load();
  e.extra = j.row.extra;
  e.rate = j.running ? j.rate.load() : 0.0;
  e.volumeId = j.row.volume;
  e.added = j.row.added;
  e.completed = j.row.completed;
  return e;
}

std::vector<DownloadEntry> DownloadManager::entries() const {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<std::pair<int64_t, DownloadEntry>> v;
  for (auto& [id, j] : jobs_) v.push_back({j->row.order, entryOf(*j)});
  std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
  std::vector<DownloadEntry> out;
  for (auto& [o, e] : v) out.push_back(std::move(e));
  return out;
}

DownloadInfo DownloadManager::info(const Item& item) const {
  std::lock_guard<std::mutex> lock(mu_);
  DownloadInfo out;
  int downloading = 0, queued = 0, paused = 0, failed = 0, unavailable = 0;
  for (auto& [id, j] : jobs_) {
    bool match = item.kind == ItemKind::Series   ? j->row.seriesId == item.id
                 : item.kind == ItemKind::Season ? j->row.seasonId == item.id
                                                 : id == item.id;
    if (!match) continue;
    ++out.items;
    DownloadState s = shownState(*j);
    bool complete = j->row.state == DownloadState::Done;
    // A download of unknown size counts for nothing until it is done.
    int64_t total = complete ? std::max<int64_t>(j->row.total, 1) : std::max<int64_t>(j->row.total, 0);
    out.total += total;
    out.bytes += complete ? total : std::min(j->live.load(), total);
    switch (s) {
      case DownloadState::Done: ++out.done; break;
      case DownloadState::Unavailable: ++out.done, ++unavailable; break;
      case DownloadState::Downloading: ++downloading; break;
      case DownloadState::Queued: ++queued; break;
      case DownloadState::Paused: ++paused; break;
      case DownloadState::Failed:
        ++failed;
        out.error = j->row.error;
        break;
      default: break;
    }
  }
  if (out.items == 0) return out;
  out.progress = out.total > 0 ? float(double(out.bytes) / double(out.total)) : 0.f;
  out.state = downloading     ? DownloadState::Downloading
              : queued        ? DownloadState::Queued
              : paused        ? DownloadState::Paused
              : failed        ? DownloadState::Failed
              : unavailable == out.items ? DownloadState::Unavailable
                                         : DownloadState::Done;
  return out;
}

bool DownloadManager::has(const std::string& itemId) const {
  std::lock_guard<std::mutex> lock(mu_);
  return jobs_.count(itemId) != 0;
}

bool DownloadManager::any() const {
  std::lock_guard<std::mutex> lock(mu_);
  return !jobs_.empty();
}

std::vector<Item> DownloadManager::meta() const {
  std::lock_guard<std::mutex> lock(mu_);
  std::vector<Item> out;
  for (auto& [id, m] : meta_) out.push_back(m);
  return out;
}

void DownloadManager::updateItem(const Item& item) {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = jobs_.find(item.id);
  if (it == jobs_.end()) {
    auto m = meta_.find(item.id);
    if (m != meta_.end()) {
      m->second.user = item.user;
      Item copy = m->second;
      io_.post([this, copy] { offline_store::saveMeta(*store_, copy); });
    }
    return;
  }
  // Keep the downloaded media source and the library; take the rest.
  Item merged = item;
  if (merged.libraryId.empty()) merged.libraryId = it->second->row.item.libraryId;
  if (merged.sources.empty() || merged.people.empty()) {
    if (merged.sources.empty()) merged.sources = it->second->row.item.sources;
    if (merged.people.empty()) merged.people = it->second->row.item.people;
    if (!merged.trickplay.valid()) merged.trickplay = it->second->row.item.trickplay;
  }
  it->second->row.item = merged;
  save(it->second->row);
}

void DownloadManager::setLibrary(const std::string& key, const std::string& libraryId) {
  std::lock_guard<std::mutex> lock(mu_);
  for (auto& [id, j] : jobs_) {
    Item& it = j->row.item;
    if ((it.id == key || it.seriesId == key) && it.libraryId != libraryId) {
      it.libraryId = libraryId;
      save(j->row);
    }
  }
  for (auto& [id, m] : meta_)
    if ((m.id == key || m.seriesId == key) && m.libraryId != libraryId) {
      m.libraryId = libraryId;
      Item copy = m;
      io_.post([this, copy] { offline_store::saveMeta(*store_, copy); });
    }
}

bool DownloadManager::localPlayable(const std::string& itemId, Playable& out, std::string* why) const {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = jobs_.find(itemId);
  if (it == jobs_.end() || it->second->row.state != DownloadState::Done) {
    if (why) *why = "not downloaded";
    return false;
  }
  const DownloadRow& r = it->second->row;
  auto v = mounted_.find(r.volume);
  if (v == mounted_.end()) {
    if (why) *why = "storage not found";
    return false;
  }
  std::string dir = v->second.path + "/" + r.folder;
  out.item = r.item;
  out.url = dir + "/" + r.file;
  out.headers.clear();
  out.local = true;
  out.mediaSourceId = r.item.sources.empty() ? r.itemId : r.item.sources[0].id;
  out.subtitles.clear();
  for (auto& s : r.files.subtitles) {
    ExternalSubtitle e;
    e.url = dir + "/" + s.file;
    e.title = s.title;
    e.language = s.language;
    e.codec = s.codec;
    e.isDefault = s.isDefault;
    e.forced = s.forced;
    out.subtitles.push_back(std::move(e));
  }
  out.trickplay = r.files.trickplayDir.empty() ? TrickplayInfo{} : r.item.trickplay;
  out.audioUrl = r.files.audioFile.empty() ? std::string() : dir + "/" + r.files.audioFile;
  return true;
}

std::string DownloadManager::folderOf(const std::string& itemId) const {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = jobs_.find(itemId);
  if (it == jobs_.end() || it->second->row.state != DownloadState::Done) return {};
  auto v = mounted_.find(it->second->row.volume);
  if (v == mounted_.end()) return {};
  return v->second.path + "/" + it->second->row.folder;
}

void DownloadManager::setWebExtras(WebExtras f) {
  std::lock_guard<std::mutex> lock(extrasMu_);
  webExtras_ = std::move(f);
}

std::string DownloadManager::artPath(const ImageRef& ref) const {
  if (!ref.valid()) return {};
  std::string p = artDir_ + "/" + artName(ref);
  return ::access(p.c_str(), R_OK) == 0 ? p : std::string();
}

std::string DownloadManager::trickplayPath(const std::string& itemId, int tile) const {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = jobs_.find(itemId);
  if (it == jobs_.end() || it->second->row.files.trickplayDir.empty()) return {};
  auto v = mounted_.find(it->second->row.volume);
  if (v == mounted_.end()) return {};
  return v->second.path + "/" + it->second->row.folder + "/" + it->second->row.files.trickplayDir + "/" +
         std::to_string(tile) + ".jpg";
}

bool DownloadManager::idle() const {
  std::lock_guard<std::mutex> lock(mu_);
  if (running_ > 0) return false;
  double now = steadyNow();
  for (auto& [id, j] : jobs_)
    if (j->row.state == DownloadState::Queued && j->retryAt <= now && mounted_.count(j->row.volume) && canRun(*j))
      return false;
  return pool_.idle() && io_.idle();
}

bool DownloadManager::waitIdle(int ms) {
  auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < until) {
    if (idle()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return idle();
}

// ---------------------------------------------------------------- transfer

bool DownloadManager::fetchFile(const std::string& url, const std::string& path, const Server& srv, Job& job,
                                int64_t* bytes) {
  net::Request r;
  r.url = url;
  if (!srv.authHeader.empty()) r.headers = {srv.authHeader};
  r.timeoutMs = 60000;
  r.cancel = job.cancel;
  net::Response res = transport_->send(r);
  if (!res.ok() || res.body.empty()) return false;
  if (!writeFileAtomic(path, res.body)) return false;
  if (bytes) *bytes += int64_t(res.body.size());
  return true;
}

bool DownloadManager::fetchMeta(const std::string& id, const Server& srv, Job& job, Item& out, int* status) {
  net::Request r;
  r.url = srv.url + "/Items/" + id + "?userId=" + srv.userId + "&fields=" + jf::kDetailFields;
  r.headers = {srv.authHeader, "Accept: application/json"};
  r.timeoutMs = 30000;
  r.cancel = job.cancel;
  net::Response res = transport_->send(r);
  if (status) *status = res.status;
  if (!res.ok()) return false;
  json j = json::parse(res.body, nullptr, false);
  if (!j.is_object()) return false;
  out = jf::parseItem(j);
  if (out.id.empty()) return false;
  // The library it is in, for its audio and subtitle defaults offline.
  std::string key = jf::libraryKey(out);
  if (!store_ || !store_->get("libof/" + key, out.libraryId) || out.libraryId.empty()) {
    net::Request a = r;
    a.url = srv.url + jf::ancestorsPath(key, srv.userId);
    net::Response ar = transport_->send(a);
    if (ar.ok()) out.libraryId = jf::parseLibraryId(json::parse(ar.body, nullptr, false));
    if (store_ && !out.libraryId.empty()) store_->put("libof/" + key, out.libraryId);
  }
  return true;
}

bool DownloadManager::fetchExtras(DownloadRow& row, Job& job, const Server& srv, const std::string& dir) {
  const Item& it = row.item;
  // Show and season pages need their own metadata and art.
  std::vector<Item> extra;
  for (const std::string& pid : {row.seriesId, row.seasonId}) {
    if (pid.empty()) continue;
    Item m;
    if (fetchMeta(pid, srv, job, m)) {
      offline_store::saveMeta(*store_, m);
      std::lock_guard<std::mutex> lock(mu_);
      meta_[m.id] = m;
      extra.push_back(m);
    } else {
      std::lock_guard<std::mutex> lock(mu_);
      if (!meta_.count(pid)) return false;  // try again later
    }
  }
  // Artwork, shared between items by name.
  std::vector<std::pair<ImageRef, bool>> refs = artRefs(it);
  for (auto& m : extra)
    for (auto& r : artRefs(m)) refs.push_back(r);
  for (auto& [ref, person] : refs) {
    if (*job.cancel) return false;
    std::string path = artDir_ + "/" + artName(ref);
    if (::access(path.c_str(), R_OK) == 0) continue;
    std::string url = srv.url + "/Items/" + ref.itemId + "/Images/" + imageType(ref.kind) + "/" +
                      std::to_string(ref.index) + "?tag=" + ref.tag + "&maxWidth=" +
                      std::to_string(artWidth(ref.kind, person)) + "&quality=90";
    fetchFile(url, path, srv, job);  // missing art is not fatal
  }
  // External subtitles.
  int64_t bytes = 0;
  row.files.subtitles.clear();
  if (!it.sources.empty()) {
    const MediaSource& src = it.sources[0];
    for (auto& s : src.streams) {
      if (s.type != "Subtitle" || !s.external) continue;
      std::string ext = subtitleExt(s.codec);
      std::string name = "subs/" + std::to_string(s.index) + "." + ext;
      std::string url = srv.url + "/Videos/" + it.id + "/" + src.id + "/Subtitles/" + std::to_string(s.index) +
                        "/0/Stream." + ext;
      if (!fetchFile(url, dir + "/" + name, srv, job, &bytes)) {
        if (*job.cancel) return false;
        LOGW("subtitle %d did not download", s.index);
        continue;
      }
      DownloadFiles::Subtitle sub;
      sub.file = name;
      sub.title = s.title;
      sub.language = s.language;
      sub.codec = s.codec;
      sub.isDefault = s.isDefault;
      sub.forced = s.forced;
      row.files.subtitles.push_back(sub);
    }
  }
  // Trickplay sheets.
  row.files.trickplayDir.clear();
  const TrickplayInfo& tp = it.trickplay;
  if (tp.valid() && tp.count > 0) {
    int per = tp.tileColumns * tp.tileRows;
    int sheets = (tp.count + per - 1) / per;
    bool all = true;
    for (int i = 0; i < sheets && all; ++i) {
      std::string url = srv.url + "/Videos/" + it.id + "/Trickplay/" + std::to_string(tp.width) + "/" +
                        std::to_string(i) + ".jpg?mediaSourceId=" + tp.mediaSourceId;
      all = fetchFile(url, dir + "/trickplay/" + std::to_string(i) + ".jpg", srv, job, &bytes);
    }
    if (*job.cancel) return false;
    if (all) row.files.trickplayDir = "trickplay";
  }
  row.extra = bytes;
  row.files.extrasDone = true;
  return true;
}

DownloadManager::Transfer DownloadManager::fetchMedia(DownloadRow& row, Job& job, const std::string& url,
                                                      const std::vector<std::string>& headers,
                                                      const std::string& dir, bool fat, std::string& error) {
  const Item& it = row.item;
  if (it.sources.empty()) {
    error = "No file";
    return Transfer::Failed;
  }
  const MediaSource& src = it.sources[0];
  if (row.file.empty()) row.file = "media." + containerExt(src.container);
  std::string path = dir + "/" + row.file, part = path + ".part";
  if (row.total <= 0) row.total = src.size;

  // Start from what is known to be on disk.
  int64_t have = std::max<int64_t>(fileSize(part), 0);
  int64_t offset = std::min(have, row.synced);
  int fd = ::open(part.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
  if (fd < 0) {
    error = "Can't write";
    return Transfer::Failed;
  }
  if (::ftruncate(fd, offset) != 0 || ::lseek(fd, offset, SEEK_SET) < 0) {
    ::close(fd);
    error = "Can't write";
    return Transfer::Failed;
  }
  if (row.total > 0 && offset == row.total) {
    // Complete before the app stopped; only the rename was missing.
    ::fdatasync(fd);
    ::close(fd);
    row.done = row.total;
    if (std::rename(part.c_str(), path.c_str()) != 0) {
      error = "Can't write";
      return Transfer::Failed;
    }
    syncDir(dir);
    return Transfer::Done;
  }
  if (fat && row.total > 0xFFFFFFFFll) {
    ::close(fd);
    ::unlink(part.c_str());
    error = "Too big for this card";
    return Transfer::Failed;
  }
  // Room for the rest, plus a margin.
  {
    int64_t total = 0, freeBytes = 0;
    if (row.total > 0 && volumes_->space(dir, total, freeBytes) && freeBytes < row.total - offset + reserveBytes) {
      ::close(fd);
      if (offset == 0) ::unlink(part.c_str());
      error = "Not enough space";
      return Transfer::NoSpace;
    }
  }

  net::Request r;
  r.url = url;
  r.headers = headers;
  if (offset > 0) r.headers.push_back("Range: bytes=" + std::to_string(offset) + "-");
  r.connectTimeoutMs = 10000;
  r.timeoutMs = 0;
  r.lowSpeedBytes = 1;
  r.lowSpeedSeconds = 30;
  r.cancel = job.cancel;

  int64_t pos = offset, synced = offset;
  bool diskFull = false, badRange = false;
  double rateT = steadyNow();
  int64_t rateBytes = pos;
  job.live = pos;
  r.onStart = [&](int status, const std::string& range, int64_t length) {
    if (offset > 0 && status == 200) {
      // The server ignored the range and sends the whole file.
      LOGW("server ignored the range request; starting over");
      if (::ftruncate(fd, 0) != 0 || ::lseek(fd, 0, SEEK_SET) < 0) return false;
      offset = pos = synced = rateBytes = 0;
      job.live = 0;
    } else if (offset > 0) {
      long long a = -1, b = -1, total = -1;
      if (std::sscanf(range.c_str(), "bytes %lld-%lld/%lld", &a, &b, &total) < 2 || a != offset) {
        badRange = true;
        return false;
      }
      if (total > 0) row.total = total;
    }
    if (status == 200 && length > 0) row.total = length;
    return true;
  };
  r.onData = [&](const char* data, size_t n) -> bool {
    size_t off = 0;
    while (off < n) {
      ssize_t w = ::write(fd, data + off, n - off);
      if (w < 0) {
        if (errno == EINTR) continue;
        if (errno == ENOSPC || errno == EFBIG || errno == EDQUOT) diskFull = true;
        return false;
      }
      off += size_t(w);
    }
    pos += int64_t(n);
    job.live = pos;
    if (pos - synced >= kSyncEvery) {
      ::fdatasync(fd);
      synced = pos;
      offline_store::saveProgress(*store_, row.itemId, pos, synced);
    }
    double now = steadyNow();
    if (now - rateT >= 1.0) {
      job.rate = double(pos - rateBytes) / (now - rateT);
      rateT = now;
      rateBytes = pos;
    }
    bump(true);
    return true;
  };
  double started = steadyNow();
  int64_t startPos = pos;
  net::Response res = transport_->send(r);
  double took = steadyNow() - started;
  if (took > 0.5 && pos > startPos)
    LOGI("transfer %.1f MB in %.1f s, %.1f MB/s", (pos - startPos) / 1e6, took, (pos - startPos) / 1e6 / took);

  if (diskFull) {
    ::close(fd);
    ::unlink(part.c_str());
    row.synced = 0;
    job.live = 0;
    error = "Disk full";
    return Transfer::DiskFull;
  }
  ::fdatasync(fd);
  ::close(fd);
  row.synced = pos;
  row.done = pos;
  offline_store::saveProgress(*store_, row.itemId, pos, pos);
  if (*job.cancel) return Transfer::Stopped;

  if (badRange) {
    LOGW("range answer does not match; starting over");
    if (::truncate(part.c_str(), 0) != 0) LOGW("could not reset the partial file");
    row.synced = row.done = 0;
    job.live = 0;
    error = "Connection lost";
    return Transfer::Retry;
  }
  if (res.status == 416 && row.total > 0 && pos == row.total) {
    // Already complete.
  } else if (!res.ok()) {
    if (res.status >= 400 && res.status < 500 && res.status != 408 && res.status != 429) {
      error = res.status == 404 ? "Not on the server" : "Server refused";
      return Transfer::Failed;
    }
    error = "Connection lost";
    return Transfer::Retry;
  }
  if (row.total > 0 && pos != row.total) {
    error = "Connection lost";
    return Transfer::Retry;
  }
  if (row.total <= 0) row.total = pos;
  if (std::rename(part.c_str(), path.c_str()) != 0) {
    error = "Can't write";
    return Transfer::Failed;
  }
  syncDir(dir);
  return Transfer::Done;
}

DownloadManager::Transfer DownloadManager::fetchWeb(DownloadRow& row, Job& job, const std::string& dir, bool fat,
                                                    std::string& error) {
  if (row.source == "direct") {
    // A media file by its address: the same resumable transfer as a
    // library file.
    if (row.item.sources.empty()) {
      MediaSource src;
      src.id = row.itemId;
      MediaUrl u = classifyUrl(row.sourceUrl);
      src.container = u.ext.empty() ? "mkv" : u.ext;
      row.item.sources.push_back(src);
    }
    row.files.extrasDone = true;
    Transfer t = fetchMedia(row, job, row.sourceUrl, {"User-Agent: matinee"}, dir, fat, error);
    if (t == Transfer::Done) writeFileAtomic(dir + "/item.json", serialize(row.item));
    return t;
  }
  WebSource* web;
  {
    std::lock_guard<std::mutex> lock(mu_);
    web = web_;
  }
  if (!web) {
    error = "Nothing can read this address";
    return Transfer::Failed;
  }
  WebSource::Job wj;
  wj.row = &row;
  wj.dir = dir;
  wj.cancel = job.cancel;
  double rateT = 0;
  bool shared = false;
  wj.progress = [&](int64_t done, int64_t total, double rate) {
    job.live = done;
    job.rate = rate;
    if (total > 0) row.total = total;
    if (total > 0 || !shared) {
      // `row` is the worker's copy: the views read the job's (the total,
      // and the title and pictures yt-dlp found for an address).
      std::lock_guard<std::mutex> lock(mu_);
      if (total > 0) job.row.total = total;
      if (!shared) job.row.item = row.item;
      shared = true;
    }
    double now = steadyNow();
    if (now - rateT > 5) {
      rateT = now;
      offline_store::saveProgress(*store_, row.itemId, done, 0);
    }
    bump(true);
  };
  wj.roomFor = [&](int64_t bytes) {
    if (fat && bytes > 0xFFFFFFFFll) return false;
    int64_t total = 0, freeBytes = 0;
    return !volumes_->space(dir, total, freeBytes) || freeBytes >= bytes + reserveBytes;
  };
  WebSource::Result r = web->fetch(wj, error);
  switch (r) {
    case WebSource::Result::Done: break;
    case WebSource::Result::Retry: return Transfer::Retry;
    case WebSource::Result::Failed: return Transfer::Failed;
    case WebSource::Result::Stopped: return Transfer::Stopped;
    case WebSource::Result::NoSpace: return Transfer::NoSpace;
  }
  // The thumbnail, for the downloads view and offline pages.
  Server none;
  for (auto& [ref, person] : artRefs(row.item)) {
    std::string path = artDir_ + "/" + artName(ref);
    if (::access(path.c_str(), R_OK) != 0 && ref.tag.rfind("https://", 0) == 0) fetchFile(ref.tag, path, none, job);
  }
  {
    std::lock_guard<std::mutex> lock(extrasMu_);
    if (webExtras_ && !*job.cancel) webExtras_(row.item, dir, job.cancel);
  }
  row.files.extrasDone = true;
  row.done = row.total;
  writeFileAtomic(dir + "/item.json", serialize(row.item));
  syncDir(dir);
  return Transfer::Done;
}

void DownloadManager::run(std::shared_ptr<Job> jp) {
  Job& job = *jp;
  Server srv;
  Volume vol;
  {
    std::lock_guard<std::mutex> lock(mu_);
    srv = server_;
    auto v = mounted_.find(job.row.volume);
    if (v != mounted_.end()) vol = v->second;
  }
  DownloadRow row;
  {
    std::lock_guard<std::mutex> lock(mu_);
    row = job.row;
  }
  Transfer result = Transfer::Retry;
  std::string error;
  std::string dir;
  bool web = !row.source.empty();
  if ((!web && !srv.valid()) || vol.path.empty() || !volumes_->prepare(vol)) {
    error = vol.path.empty() ? "Storage not found" : "Can't write";
    result = vol.path.empty() ? Transfer::Retry : Transfer::Failed;
  } else if (web) {
    dir = vol.path + "/" + row.folder;
    std::error_code ec;
    fs::create_directories(dir, ec);
    DownloadRow work = row;
    result = fetchWeb(work, job, dir, vol.fat, error);
    job.rate = 0;
    std::lock_guard<std::mutex> lock(mu_);
    job.row.item = work.item;
    job.row.files = work.files;
    job.row.file = work.file;
    job.row.total = work.total;
    job.row.done = work.done;
    job.row.synced = work.synced;
    if (*job.cancel && result != Transfer::Done) result = Transfer::Stopped;
  } else {
    dir = vol.path + "/" + row.folder;
    std::error_code ec;
    fs::create_directories(dir, ec);
    // Work on a copy of the row; the lock is not held over I/O.
    DownloadRow work = row;
    // Fresh metadata on the first pass.
    if (!row.files.extrasDone) {
      Item fresh;
      int status = 0;
      if (fetchMeta(row.itemId, srv, job, fresh, &status)) {
        work.item = fresh;
        work.seriesId = fresh.seriesId;
        work.seasonId = fresh.seasonId;
        if (!fresh.sources.empty() && fresh.sources[0].size > 0) work.total = fresh.sources[0].size;
      } else if (status == 404) {
        error = "Not on the server";
        result = Transfer::Failed;
      }
      if (result != Transfer::Failed && !*job.cancel) {
        if (!fetchExtras(work, job, srv, dir)) {
          error = "Connection lost";
          result = *job.cancel ? Transfer::Stopped : Transfer::Retry;
        } else {
          // Keep a copy of the metadata next to the file.
          writeFileAtomic(dir + "/item.json", serialize(work.item));
          std::lock_guard<std::mutex> lock(mu_);
          job.row.item = work.item;
          job.row.files = work.files;
          job.row.extra = work.extra;
          job.row.total = work.total;
          job.row.seriesId = work.seriesId;
          job.row.seasonId = work.seasonId;
          save(job.row);
        }
      }
    }
    if (work.files.extrasDone && result == Transfer::Retry && error.empty()) {
      const MediaSource* src = work.item.sources.empty() ? nullptr : &work.item.sources[0];
      std::string url = srv.url + "/Videos/" + work.itemId + "/stream?static=true&mediaSourceId=" +
                        (src ? src->id : std::string()) + "&deviceId=" + srv.deviceId;
      result = fetchMedia(work, job, url, {srv.authHeader}, dir, vol.fat, error);
      job.rate = 0;
      std::lock_guard<std::mutex> lock(mu_);
      job.row.file = work.file;
      job.row.total = work.total;
      job.row.done = work.done;
      job.row.synced = work.synced;
    }
    if (*job.cancel && result != Transfer::Done) result = Transfer::Stopped;
  }

  bool removed = false;
  std::string netError;
  {
    std::lock_guard<std::mutex> lock(mu_);
    job.running = false;
    --running_;
    DownloadRow& r = job.row;
    bool moved = job.moveReq;
    job.moveReq = false;
    if (viaYtdlp(r) && result != Transfer::Stopped) ytdlpNextAt_ = steadyNow() + ytdlpGap;
    if (job.removeReq) {
      removed = true;
    } else if (result == Transfer::Stopped && moved && !job.pauseReq) {
      r.state = DownloadState::Queued;
      job.retryAt = 0;
      LOGI("download moves to the other server address");
    } else if (result == Transfer::Stopped) {
      // Paused by the user, or the app is closing (stays queued).
      r.state = job.pauseReq ? DownloadState::Paused : DownloadState::Queued;
    } else if (result == Transfer::Done) {
      r.state = DownloadState::Done;
      r.done = r.total;
      r.completed = unixNow();
      r.error.clear();
      job.attempts = 0;
      ++libraryVersion_;
      LOGI("download complete (%lld bytes)", (long long)r.total);
    } else if (result == Transfer::Retry) {
      r.state = DownloadState::Queued;
      r.error = error;
      // A connection that moved data before dropping retries soon; one
      // that got nowhere waits longer each time, up to 5 minutes.
      if (r.done > row.done) job.attempts = 0;
      ++job.attempts;
      double delay = r.done > row.done ? std::min(1.0, retryDelay)
                                       : std::min(300.0, retryDelay * std::pow(2.0, std::min(job.attempts - 1, 6)));
      job.retryAt = steadyNow() + delay;
      LOGW("download interrupted (%s), retry in %.0f s", error.c_str(), job.retryAt - steadyNow());
      if (error == "Connection lost" && onNetError && !web) netError = srv.url;
    } else {
      r.state = DownloadState::Failed;
      r.error = error;
      LOGW("download failed: %s", error.c_str());
    }
    if (!removed) save(r);
    pump();
  }
  if (removed) finishRemove(job.row);
  if (!netError.empty()) onNetError(netError);
  bump();
}

}  // namespace mt::media
