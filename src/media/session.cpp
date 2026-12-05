#include "media/session.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>

#include <nlohmann/json.hpp>

namespace mt::media {

using nlohmann::json;

namespace {

bool readFile(const std::string& path, std::string& out) {
  std::ifstream f(path);
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

}  // namespace

// Writes through a temp file created with 0600, then renames over `path`.
bool writePrivate(const std::string& path, const std::string& text) {
  std::string tmp = path + ".tmp";
  int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  fchmod(fd, 0600);
  bool ok = ::write(fd, text.data(), text.size()) == ssize_t(text.size());
  ok = ::fsync(fd) == 0 && ok;
  ::close(fd);
  if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) {
    ::unlink(tmp.c_str());
    return false;
  }
  return true;
}

namespace {

std::string get(const json& j, const char* k) {
  auto it = j.find(k);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

}  // namespace

namespace {

// FNV-1a; the folder name must not reveal the server or the user.
std::string hashKey(const std::string& text) {
  uint64_t h = 1469598103934665603ull;
  for (char c : text) {
    h ^= uint8_t(c);
    h *= 1099511628211ull;
  }
  char buf[20];
  std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
  return buf;
}

}  // namespace

std::string Session::addressKey() const { return hashKey(serverUrl + "|" + userId); }
std::string Session::idKey() const { return serverId.empty() ? addressKey() : hashKey("id:" + serverId + "|" + userId); }
std::string Session::cacheKey() const { return storeKey.empty() ? addressKey() : storeKey; }

std::string chooseStoreKey(const Session& s, const std::string& cacheRoot) {
  struct stat st;
  std::string old = s.addressKey();
  if (::stat((cacheRoot + "/" + old).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) return old;
  return s.idKey();
}

bool loadSession(const std::string& path, Session& out) {
  std::string text;
  if (!readFile(path, text)) return false;
  json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return false;
  Session s;
  s.serverUrl = get(j, "serverUrl");
  s.localUrl = get(j, "localUrl");
  s.storeKey = get(j, "storeKey");
  s.serverId = get(j, "serverId");
  s.serverName = get(j, "serverName");
  s.userId = get(j, "userId");
  s.userName = get(j, "userName");
  s.accessToken = get(j, "accessToken");
  s.deviceId = get(j, "deviceId");
  if (!s.valid()) return false;
  out = s;
  return true;
}

bool saveSession(const std::string& path, const Session& s) {
  json j = {{"serverUrl", s.serverUrl}, {"serverId", s.serverId}, {"serverName", s.serverName},
            {"userId", s.userId},       {"userName", s.userName}, {"accessToken", s.accessToken},
            {"deviceId", s.deviceId}};
  if (!s.localUrl.empty()) j["localUrl"] = s.localUrl;
  if (!s.storeKey.empty()) j["storeKey"] = s.storeKey;
  return writePrivate(path, j.dump(2) + "\n");
}

void removeSession(const std::string& path) { ::unlink(path.c_str()); }

bool loadDevSession(const std::string& path, Session& out) {
  std::string text;
  if (!readFile(path, text)) return false;
  json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return false;
  Session s;
  s.serverUrl = normalizeServerUrl(get(j, "jellyfin_url"));
  s.localUrl = normalizeServerUrl(get(j, "jellyfin_local_url"));
  s.userId = get(j, "user_id");
  s.accessToken = get(j, "access_token");
  s.deviceId = get(j, "device_id");
  if (!s.valid()) return false;
  out = s;
  return true;
}

std::string deviceIdFor(const std::string& path) {
  std::string text;
  if (readFile(path, text)) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    if (text.size() >= 16) return text;
  }
  std::random_device rd;
  std::string id;
  const char* hex = "0123456789abcdef";
  for (int i = 0; i < 32; ++i) id += hex[rd() & 15];
  writePrivate(path, id + "\n");
  return id;
}

std::string normalizeServerUrl(const std::string& typed) {
  std::string s;
  for (char c : typed)
    if (!std::isspace(static_cast<unsigned char>(c))) s += c;
  if (s.empty()) return s;
  if (s.find("://") == std::string::npos) s = "http://" + s;
  while (!s.empty() && s.back() == '/') s.pop_back();
  return s;
}

}  // namespace mt::media
