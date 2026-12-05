#include "core/config.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>

#include "core/log.h"

namespace mt {

static std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return {};
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

bool Config::load(const std::string& path) {
  std::ifstream in(path);
  if (!in) return false;
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    values_[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
  }
  return true;
}

bool Config::save(const std::string& path) const {
  std::string tmp = path + ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) {
      LOGW("cannot write %s", tmp.c_str());
      return false;
    }
    for (auto& [k, v] : values_) out << k << " = " << v << "\n";
    if (!out.good()) return false;
  }
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}

std::string Config::getString(const std::string& key, const std::string& def) const {
  auto it = values_.find(key);
  return it == values_.end() ? def : it->second;
}

float Config::getFloat(const std::string& key, float def) const {
  auto it = values_.find(key);
  if (it == values_.end()) return def;
  char* end = nullptr;
  float v = std::strtof(it->second.c_str(), &end);
  return end && end != it->second.c_str() ? v : def;
}

int Config::getInt(const std::string& key, int def) const {
  auto it = values_.find(key);
  if (it == values_.end()) return def;
  char* end = nullptr;
  long v = std::strtol(it->second.c_str(), &end, 10);
  return end && end != it->second.c_str() ? int(v) : def;
}

bool Config::getBool(const std::string& key, bool def) const {
  auto it = values_.find(key);
  if (it == values_.end()) return def;
  return it->second == "true" || it->second == "1" || it->second == "yes";
}

void Config::setFloat(const std::string& key, float value) {
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.6g", value);
  values_[key] = buf;
}

}  // namespace mt
