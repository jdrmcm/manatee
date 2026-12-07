#include "core/paths.h"

#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace mt {

static std::string xdg(const char* var, const char* fallback) {
  const char* v = std::getenv(var);
  if (v && *v) return std::string(v) + "/matinee";
  const char* home = std::getenv("HOME");
  return std::string(home ? home : ".") + "/" + fallback + "/matinee";
}

std::string configDir() { return xdg("XDG_CONFIG_HOME", ".config"); }
std::string stateDir() { return xdg("XDG_STATE_HOME", ".local/state"); }
std::string cacheDir() { return xdg("XDG_CACHE_HOME", ".cache"); }
std::string dataDir() { return xdg("XDG_DATA_HOME", ".local/share"); }

std::string assetDir() {
  static std::string cached = [] {
    if (const char* v = std::getenv("MATINEE_ASSETS"); v && *v) return std::string(v);
    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) {
      fs::path installed = exe.parent_path().parent_path() / "share" / "matinee";
      if (fs::exists(installed / "fonts", ec)) return installed.string();
    }
    return std::string(MATINEE_ASSET_DIR);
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
