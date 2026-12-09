// Environments: what surrounds the screen. Void is nothing (black, and in
// XR no projection layer at all). The others are 360 degree panoramas
// drawn on a sphere far behind the screen.
//
// Each panorama is a folder, in one of two places with the same layout:
//   <assets>/environments/<id>/               bundled with the app
//   $XDG_DATA_HOME/manatee/environments/<id>/  added by hand (and later
//                                              Steam Workshop items)
// holding
//   panorama.jpg   equirectangular, 2:1, the middle of the picture ahead
//   info.json      {"name": "Lakeside", "dim": 0.6, "yaw": 0, "order": 3,
//                   "author": "...", "source": "...", "license": "..."}
//                  all optional; the folder name stands in for the name
//   thumb.jpg      optional, about 384x192, for the picker
// The files in a user folder are untrusted: the panorama is only ever
// decoded as a JPEG, with limits on its size, and info.json is read with
// limits on every field.
#pragma once

#include <string>
#include <vector>

namespace mt {

constexpr const char* kVoidEnvironment = "void";

struct EnvironmentInfo {
  std::string id;        // the folder's name; kVoidEnvironment for Void
  std::string name;      // shown in the picker
  std::string dir;       // empty for Void
  std::string panorama;  // path of panorama.jpg
  std::string thumb;     // path of thumb.jpg, empty if there is none
  float dim = 0.7f;      // brightness the panorama shows at, 0.2..1 (linear)
  float yaw = 0;         // radians the panorama is turned by, about the vertical
  int order = 1000;      // bundled ones sort by this
  bool bundled = false;
  std::string author, source, license;
  bool isVoid() const { return id == kVoidEnvironment; }
};

// Panorama files larger than this are not read.
constexpr long long kMaxPanoramaBytes = 64ll << 20;

// Fills `out` from info.json text; what is missing, of the wrong type or
// out of range keeps its value.
void parseEnvironmentInfo(const std::string& json, EnvironmentInfo& out);
// Reads the folder `dir` (named by its id). False if it holds no
// panorama.jpg that could be one (a regular file, not too large, starting
// like a JPEG).
bool readEnvironment(const std::string& dir, bool bundled, EnvironmentInfo& out);
// Void first, then the bundled ones by order, then the user's by name. A
// user folder with a bundled one's id takes its place. Either directory
// may be missing.
std::vector<EnvironmentInfo> listEnvironments(const std::string& bundledDir, const std::string& userDir);
// The entry for `id`, or Void.
const EnvironmentInfo& findEnvironment(const std::vector<EnvironmentInfo>& list, const std::string& id);
// Writes a picker picture of the middle of `panorama` to `outPath` as a
// JPEG (decoded at an eighth of its size, so it is quick). Worker thread.
bool makeEnvironmentThumb(const std::string& panorama, const std::string& outPath);

}  // namespace mt
