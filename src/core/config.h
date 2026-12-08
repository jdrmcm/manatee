// Flat key = value settings file. Keys use dots for grouping ("screen.width").
#pragma once

#include <map>
#include <string>

namespace mt {

class Config {
 public:
  bool load(const std::string& path);
  bool save(const std::string& path) const;  // writes a temp file, then renames

  bool has(const std::string& key) const { return values_.count(key) != 0; }
  std::string getString(const std::string& key, const std::string& def = {}) const;
  float getFloat(const std::string& key, float def = 0) const;
  int getInt(const std::string& key, int def = 0) const;
  bool getBool(const std::string& key, bool def = false) const;

  void set(const std::string& key, const std::string& value) { values_[key] = value; }
  void setFloat(const std::string& key, float value);
  void setInt(const std::string& key, int value) { values_[key] = std::to_string(value); }
  void setBool(const std::string& key, bool value) { values_[key] = value ? "true" : "false"; }
  void remove(const std::string& key) { values_.erase(key); }

  const std::map<std::string, std::string>& values() const { return values_; }

 private:
  std::map<std::string, std::string> values_;
};

}  // namespace mt
