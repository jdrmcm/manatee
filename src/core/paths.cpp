#include "core/paths.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace mt {

namespace {

std::string xdgBase(const char* var, const char* fallback) {
  const char* v = std::getenv(var);
  if (v && *v) return v;
  const char* home = std::getenv("HOME");
  return std::string(home ? home : ".") + "/" + fallback;
}

struct Kind {
  const char* var;
  const char* fallback;
};
constexpr Kind kKinds[4] = {{"XDG_CONFIG_HOME", ".config"},
                            {"XDG_STATE_HOME", ".local/state"},
                            {"XDG_CACHE_HOME", ".cache"},
                            {"XDG_DATA_HOME", ".local/share"}};

std::mutex g_dirsMutex;
std::string g_dirs[4];

// Under the lock.
std::string resolve(int k, bool move, std::vector<std::string>* notes) {
  if (g_dirs[k].empty()) {
    std::string base = xdgBase(kKinds[k].var, kKinds[k].fallback), note;
    g_dirs[k] = adoptOldDir(base + "/" + kOldName, base + "/manatee", move, note);
    if (!note.empty()) {
      if (notes) notes->push_back(note);
      else std::fprintf(stderr, "%s\n", note.c_str());
    }
  }
  return g_dirs[k];
}

std::string dir(int k) {
  std::lock_guard<std::mutex> lock(g_dirsMutex);
  return resolve(k, true, nullptr);
}

}  // namespace

std::string configDir() { return dir(0); }
std::string stateDir() { return dir(1); }
std::string cacheDir() { return dir(2); }
std::string dataDir() { return dir(3); }

std::string oldDataDir() { return xdgBase(kKinds[3].var, kKinds[3].fallback) + "/" + kOldName; }

std::string adoptOldDir(const std::string& oldPath, const std::string& newPath, bool move, std::string& note) {
  std::error_code ec;
  if (fs::exists(newPath, ec) || !fs::is_directory(oldPath, ec)) return newPath;
  if (!move) {
    note = "using " + oldPath + " as it is: the old app is running";
    return oldPath;
  }
  if (::rename(oldPath.c_str(), newPath.c_str()) == 0) {
    note = "moved " + oldPath + " to " + newPath;
    return newPath;
  }
  note = "could not move " + oldPath + " to " + newPath + " (" + std::strerror(errno) + "); using it where it is";
  return oldPath;
}

std::vector<std::string> migrateOldDirs(bool move) {
  std::vector<std::string> notes;
  std::lock_guard<std::mutex> lock(g_dirsMutex);
  for (int k = 0; k < 4; ++k) resolve(k, move, &notes);
  return notes;
}

std::string assetDir() {
  static std::string cached = [] {
    if (const char* v = std::getenv("MANATEE_ASSETS"); v && *v) return std::string(v);
    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) {
      fs::path installed = exe.parent_path().parent_path() / "share" / "manatee";
      if (fs::exists(installed / "fonts", ec)) return installed.string();
    }
    return std::string(MANATEE_ASSET_DIR);
  }();
  return cached;
}

std::string assetPath(const std::string& rel) { return assetDir() + "/" + rel; }

std::string exeDir() {
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  return ec ? std::string() : exe.parent_path().string();
}

bool ensureDir(const std::string& path) {
  std::error_code ec;
  fs::create_directories(path, ec);
  return !ec;
}

}  // namespace mt
