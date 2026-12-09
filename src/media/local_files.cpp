#include "media/local_files.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>

#include "media/media_url.h"
#include "media/volumes.h"

namespace fs = std::filesystem;

namespace mt::media {

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower((unsigned char)c));
  return s;
}

bool diskFs(const std::string& t) {
  static const char* kinds[] = {"vfat", "exfat", "ext4", "ext3", "ext2", "btrfs", "f2fs", "ntfs", "ntfs3", "fuseblk", "xfs"};
  for (const char* k : kinds)
    if (t == k) return true;
  return false;
}

}  // namespace

bool isVideoFile(const std::string& name) {
  static const char* exts[] = {".mkv", ".mp4", ".m4v", ".mov", ".webm", ".avi", ".ts", ".m2ts", ".mts",
                               ".wmv", ".flv", ".mpg", ".mpeg", ".ogv", ".3gp", ".vob"};
  std::string n = lower(name);
  for (const char* e : exts) {
    size_t l = std::char_traits<char>::length(e);
    if (n.size() > l && n.compare(n.size() - l, l, e) == 0) return true;
  }
  return false;
}

std::vector<LocalPlace> localPlaces(const std::string& home, const std::string& mounts,
                                    const std::vector<std::string>& prefixes) {
  std::vector<LocalPlace> out;
  if (!home.empty()) out.push_back({"Videos", home + "/Videos", false, false});
  for (const MountEntry& m : parseMounts(mounts)) {
    if (!diskFs(m.fstype)) continue;
    bool under = false;
    for (auto& p : prefixes) under |= m.path.size() > p.size() && m.path.compare(0, p.size(), p) == 0;
    if (!under) continue;
    LocalPlace pl;
    pl.path = m.path;
    pl.removable = true;
    pl.card = m.device.rfind("/dev/mmcblk", 0) == 0;
    pl.name = pl.card ? "microSD card" : "USB drive";
    // As the downloads' volume list names them: a label, but not a device
    // name (mmcblk0p1, sda1).
    std::string label = fs::path(m.path).filename().string();
    if (!label.empty() && label.rfind("mmcblk", 0) != 0 && label.rfind("sd", 0) != 0) pl.name += " \xC2\xB7 " + label;
    bool dup = false;
    for (auto& o : out) dup |= o.path == pl.path;
    if (dup) continue;
    out.push_back(std::move(pl));
  }
  return out;
}

bool listFolder(const std::string& path, std::vector<LocalEntry>& out, std::string& error) {
  out.clear();
  std::error_code ec;
  fs::directory_iterator it(path, fs::directory_options::skip_permission_denied, ec);
  if (ec) {
    error = ec == std::errc::no_such_file_or_directory ? "This folder does not exist." : "Can't open this folder.";
    return false;
  }
  for (; it != fs::directory_iterator(); it.increment(ec)) {
    if (ec) break;
    const fs::directory_entry& d = *it;
    std::string name = d.path().filename().string();
    if (name.empty() || name[0] == '.') continue;
    std::error_code e2;
    bool folder = d.is_directory(e2);
    if (!folder && !(d.is_regular_file(e2) && isVideoFile(name))) continue;
    LocalEntry le;
    le.name = name;
    le.path = d.path().string();
    le.folder = folder;
    if (!folder) le.size = int64_t(d.file_size(e2));
    auto t = d.last_write_time(e2);
    if (!e2) {
      auto sys = std::chrono::time_point_cast<std::chrono::seconds>(
          t - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
      le.modified = sys.time_since_epoch().count();
    }
    out.push_back(std::move(le));
  }
  std::sort(out.begin(), out.end(), [](const LocalEntry& a, const LocalEntry& b) {
    if (a.folder != b.folder) return a.folder;
    std::string la = lower(a.name), lb = lower(b.name);
    return la != lb ? la < lb : a.name < b.name;
  });
  error.clear();
  return true;
}

Item localFileItem(const std::string& path) {
  Item it;
  std::string h = directItemId("file://" + path);  // "web:url:<hash>"
  it.id = "web:file:" + h.substr(h.rfind(':') + 1);
  it.kind = ItemKind::Video;
  it.name = fs::path(path).stem().string();
  return it;
}

}  // namespace mt::media
