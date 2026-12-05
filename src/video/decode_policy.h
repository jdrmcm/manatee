// When to ask for hardware decoding. A V4L2 decoder node (the Steam Frame's
// /dev/video-dec0) gets mpv's v4l2m2m-copy first, then mpv's safe list.
// Streams the hardware got wrong or failed on go to software, and the same
// codec and bit depth class skip the hardware for the rest of the session.
#pragma once

#include <filesystem>
#include <fstream>
#include <set>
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
  // software: Iris gives 10-bit pictures only in its compressed format,
  // which nothing here can read, and some 10-bit streams crash its firmware.
  explicit DecodePolicy(const std::string& hwdec) {
    if (hwdec.rfind("v4l2m2m", 0) == 0)
      for (const char* c : {"h264", "hevc", "vp9"}) failed_.insert(key(c, true));
  }
  // A stream class: codec and whether it has more than 8 bits per sample.
  static std::string key(const std::string& codec, bool deep) { return codec + (deep ? "/deep" : "/8-bit"); }
  bool failed(const std::string& key) const { return failed_.count(key) > 0; }
  void recordFailure(const std::string& key) { failed_.insert(key); }

 private:
  std::set<std::string> failed_;
};

}  // namespace mt
