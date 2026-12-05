// When to ask for hardware decoding. A V4L2 decoder node (the Steam Frame's
// /dev/video-dec0) gets mpv's v4l2m2m-copy first, then mpv's safe list.
// Streams the hardware got wrong or failed on go to software, and the same
// codec and profile skip the hardware for the rest of the session.
#pragma once

#include <set>
#include <string>

#include <unistd.h>

namespace mt {

inline std::string defaultHwdec() {
  return access("/dev/video-dec0", R_OK | W_OK) == 0 ? "v4l2m2m-copy,auto-safe" : "auto-safe";
}

// More than 8 bits per sample, from mpv's codec-profile ("Main 10",
// "High 10", "Main 4:2:2 10", VP9 "Profile 2").
inline bool deepProfile(const std::string& profile) {
  return profile.find("10") != std::string::npos || profile.find("12") != std::string::npos ||
         profile == "Profile 2" || profile == "Profile 3";
}

// Decoder output that holds only 8 bits per sample.
inline bool eightBitFormat(const std::string& pixfmt) {
  return pixfmt == "nv12" || pixfmt == "nv21" || pixfmt == "yuv420p" || pixfmt == "yuvj420p";
}

class DecodePolicy {
 public:
  static std::string key(const std::string& codec, const std::string& profile) { return codec + "/" + profile; }
  bool failed(const std::string& key) const { return failed_.count(key) > 0; }
  void recordFailure(const std::string& key) { failed_.insert(key); }

 private:
  std::set<std::string> failed_;
};

}  // namespace mt
