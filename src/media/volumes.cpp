#include "media/volumes.h"

#include <sys/statvfs.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <set>
#include <sstream>

#include "core/log.h"
#include "core/paths.h"

namespace fs = std::filesystem;

namespace mt::media {

namespace {

std::string readText(const std::string& path) {
  std::ifstream f(path);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

std::string unescape(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 3 < s.size() && std::isdigit((unsigned char)s[i + 1])) {
      int v = (s[i + 1] - '0') * 64 + (s[i + 2] - '0') * 8 + (s[i + 3] - '0');
      out += char(v);
      i += 3;
    } else {
      out += s[i];
    }
  }
  return out;
}

bool diskFs(const std::string& t) {
  static const char* kinds[] = {"vfat", "exfat", "ext4", "ext3", "ext2", "btrfs", "f2fs", "ntfs", "ntfs3", "fuseblk", "xfs"};
  for (const char* k : kinds)
    if (t == k) return true;
  return false;
}

std::string newId() {
  std::random_device rd;
  const char* hex = "0123456789abcdef";
  std::string id = "card-";
  for (int i = 0; i < 12; ++i) id += hex[rd() & 15];
  return id;
}

std::string trim(std::string s) {
  while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
  while (!s.empty() && std::isspace((unsigned char)s.front())) s.erase(s.begin());
  return s;
}

// The card's id: the marker, else the one written under the old name.
std::string readMarker(const std::string& folder) {
  std::string id = trim(readText(folder + "/" + VolumeList::kMarker));
  if (id.empty()) id = trim(readText(folder + "/" + VolumeList::kOldMarker));
  return id;
}

}  // namespace

std::string SystemVolumes::mounts() {
  const char* alt = std::getenv("MANATEE_MOUNTS");
  return readText(alt && *alt ? alt : "/proc/mounts");
}

bool SystemVolumes::space(const std::string& path, int64_t& total, int64_t& free) {
  struct statvfs st {};
  if (statvfs(path.c_str(), &st) != 0) return false;
  total = int64_t(st.f_blocks) * int64_t(st.f_frsize);
  free = int64_t(st.f_bavail) * int64_t(st.f_frsize);
  return true;
}

std::vector<MountEntry> parseMounts(const std::string& text) {
  std::vector<MountEntry> out;
  std::stringstream lines(text);
  std::string line;
  while (std::getline(lines, line)) {
    std::stringstream ws(line);
    MountEntry m;
    if (!(ws >> m.device >> m.path >> m.fstype)) continue;
    m.device = unescape(m.device);
    m.path = unescape(m.path);
    out.push_back(std::move(m));
  }
  return out;
}

VolumeList::VolumeList(VolumeSource* source, std::string internalRoot)
    : source_(source), internalRoot_(std::move(internalRoot)) {
  removablePrefixes = {"/run/media/", "/media/", "/mnt/"};
  if (const char* p = std::getenv("MANATEE_REMOVABLE_PREFIX"); p && *p) removablePrefixes.push_back(p);
}

bool VolumeList::removable(const MountEntry& m) const {
  if (!diskFs(m.fstype)) return false;
  for (auto& p : removablePrefixes)
    if (m.path.size() > p.size() && m.path.compare(0, p.size(), p) == 0) return true;
  return false;
}

std::string VolumeList::cardFolder(const std::string& mountPath) {
  std::string note;
  std::string folder = adoptOldDir(mountPath + "/" + kOldFolder, mountPath + "/" + kFolder, true, note);
  if (!note.empty()) {
    static std::mutex m;
    static std::set<std::string> told;
    std::lock_guard<std::mutex> lock(m);
    if (told.insert(note).second) LOGI("downloads: %s", note.c_str());
  }
  // The marker under its new name too, when it can be written.
  std::error_code ec;
  std::string oldMarker = folder + "/" + kOldMarker, marker = folder + "/" + kMarker;
  if (!fs::exists(marker, ec) && fs::exists(oldMarker, ec)) fs::rename(oldMarker, marker, ec);
  return folder;
}

Volume VolumeList::internal() {
  Volume v;
  v.id = kInternal;
  v.path = internalRoot_;
  v.label = "Internal storage";
  v.available = true;
  std::error_code ec;
  fs::create_directories(internalRoot_, ec);
  source_->space(internalRoot_, v.total, v.free);
  return v;
}

std::vector<Volume> VolumeList::list() {
  std::vector<Volume> out{internal()};
  for (auto& m : parseMounts(source_->mounts())) {
    if (!removable(m)) continue;
    Volume v;
    v.path = cardFolder(m.path);
    std::string marker = readMarker(v.path);
    v.id = marker.empty() ? "mount:" + m.path : marker;
    std::string name = fs::path(m.path).filename().string();
    bool sd = m.device.rfind("/dev/mmcblk", 0) == 0;
    v.label = sd ? "microSD card" : "USB drive";
    // Cards mounted by device name (mmcblk0p1) say nothing more.
    if (!name.empty() && name.rfind("mmcblk", 0) != 0 && name.rfind("sd", 0) != 0) v.label += " \xC2\xB7 " + name;
    v.removable = true;
    v.available = true;
    v.fat = m.fstype == "vfat";
    source_->space(m.path, v.total, v.free);
    bool dup = false;
    for (auto& o : out) dup |= o.id == v.id;
    if (!dup) out.push_back(std::move(v));
  }
  return out;
}

bool VolumeList::find(const std::string& id, Volume& out) {
  if (id.empty() || id == kInternal) {
    out = internal();
    return true;
  }
  for (auto& v : list())
    if (v.id == id) {
      out = v;
      return true;
    }
  return false;
}

bool VolumeList::prepare(Volume& v) {
  std::error_code ec;
  fs::create_directories(v.path, ec);
  if (ec) return false;
  if (!v.removable) return true;
  std::string marker = v.path + "/" + kMarker;
  std::string id = readMarker(v.path);
  if (id.empty()) {
    id = newId();
    std::string tmp = marker + ".tmp";
    {
      std::ofstream f(tmp);
      f << id << "\n";
      if (!f) return false;
    }
    fs::rename(tmp, marker, ec);
    if (ec) return false;
  }
  v.id = id;
  return true;
}

}  // namespace mt::media
