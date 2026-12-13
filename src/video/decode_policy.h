// When to ask for hardware decoding. A V4L2 decoder node (the Steam Frame's
// /dev/video-dec0) gets mpv's v4l2m2m-copy first, then mpv's safe list.
// A stream the hardware fails on goes to software for that file. After
// three such files in a row, its codec and bit depth class skips the
// hardware for the rest of the session. One that gives wrong pictures skips
// it at once.
// 10-bit HEVC goes to the hardware only when the Q10C converter
// (video/q10c/) works on this device.
#pragma once

#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include <unistd.h>

namespace mt {

// A V4L2 decoder: the /dev/video-dec0 link, or a video4linux device named
// as a decoder (the link goes stale when the Iris firmware restarts and the
// node comes back under a new number).
inline bool hasV4l2Decoder() {
  if (access("/dev/video-dec0", R_OK | W_OK) == 0) return true;
  std::error_code ec;
  for (const auto& e : std::filesystem::directory_iterator("/sys/class/video4linux", ec)) {
    std::ifstream f(e.path() / "name");
    std::string name;
    std::getline(f, name);
    if (name.find("decoder") != std::string::npos &&
        access(("/dev/" + e.path().filename().string()).c_str(), R_OK | W_OK) == 0)
      return true;
  }
  return false;
}

inline std::string defaultHwdec() { return hasV4l2Decoder() ? "v4l2m2m-copy,auto-safe" : "auto-safe"; }

// More than 8 bits per sample, from mpv's codec-profile ("Main 10",
// "High 10", "Main 4:2:2 10", VP9 "Profile 2").
inline bool deepProfile(const std::string& profile) {
  return profile.find("10") != std::string::npos || profile.find("12") != std::string::npos ||
         profile == "Profile 2" || profile == "Profile 3";
}

// Decoder output with more than 8 bits per sample (software decoding).
inline bool deepFormat(const std::string& pixfmt) {
  for (const char* f : {"p10", "p12", "p16", "p010", "p016"})
    if (pixfmt.find(f) != std::string::npos) return true;
  return false;
}

// Decoder output that holds only 8 bits per sample.
inline bool eightBitFormat(const std::string& pixfmt) {
  return pixfmt == "nv12" || pixfmt == "nv21" || pixfmt == "yuv420p" || pixfmt == "yuvj420p";
}

class DecodePolicy {
 public:
  DecodePolicy() = default;
  // With V4L2 first, streams known to have more than 8 bits go straight to
  // software: Iris gives 10-bit pictures only in its compressed format
  // (Q10C), which only the converter reads, and only for HEVC.
  explicit DecodePolicy(const std::string& hwdec) : v4l2_(hwdec.rfind("v4l2m2m", 0) == 0) {}
  // A stream class: codec and whether it has more than 8 bits per sample.
  static std::string key(const std::string& codec, bool deep) { return codec + (deep ? "/deep" : "/8-bit"); }
  // The Q10C converter works: 10-bit HEVC may go to the hardware.
  void setTenBitHevc(bool on) { tenBitHevc_ = on; }
  // Start this class in software.
  bool failed(const std::string& key) const {
    if (auto it = fails_.find(key); it != fails_.end() && it->second >= kMaxFailures) return true;
    if (!v4l2_) return false;
    if (key == "hevc/deep") return !tenBitHevc_;
    return key.ends_with("/deep");
  }
  // More than 10 bits (the server's bit depth or a 12-bit profile): no V4L2
  // decoder here takes it.
  bool tooDeep(const std::string& profile, int depth) const {
    return v4l2_ && (depth > 10 || profile.find("12") != std::string::npos);
  }
  // Files of one class that fail in a row before the class stays in software.
  static constexpr int kMaxFailures = 3;
  // The hardware failed on a file of this class. Returns the failures in a row.
  int recordFailure(const std::string& key) { return ++fails_[key]; }
  // A file of this class played in hardware to its end: count again from 0.
  void recordSuccess(const std::string& key) { fails_.erase(key); }
  // The hardware gets this class wrong every time: software from now on.
  void block(const std::string& key) { fails_[key] = kMaxFailures; }

 private:
  std::map<std::string, int> fails_;  // failures in a row, by class
  bool v4l2_ = false;
  bool tenBitHevc_ = false;
};

}  // namespace mt
