// How a video's picture is laid out: flat or on a sphere around the viewer,
// one picture or one per eye, and where each eye's picture sits in the
// frame. Pure: no GPU, no player, so the tests cover all of it.
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace mt {

// Sphere180 and Sphere360 are equirectangular: the first covers the half of
// the sphere in front, the second all of it.
enum class Projection { Flat, Sphere180, Sphere360 };
enum class StereoPacking { Mono, SideBySide, TopBottom };

struct VideoLayout {
  Projection projection = Projection::Flat;
  StereoPacking packing = StereoPacking::Mono;
  // Flat 3D only: each eye's picture is squeezed to half its width (side
  // by side) or height (top and bottom), so the frame keeps a film's shape.
  bool squeezed = false;
  // The right eye's picture comes first (left half or top half).
  bool swapEyes = false;

  bool spherical() const { return projection != Projection::Flat; }
  bool stereo() const { return packing != StereoPacking::Mono; }
  bool plain() const { return !spherical() && !stereo(); }
  bool operator==(const VideoLayout& o) const {
    return projection == o.projection && packing == o.packing && squeezed == o.squeezed && swapEyes == o.swapEyes;
  }
  bool operator!=(const VideoLayout& o) const { return !(*this == o); }
};

// A part of the frame, in fractions of it, from the top left.
struct FrameRect {
  float x = 0, y = 0, w = 1, h = 1;
};

// The part of the frame eye 0 (left) or 1 (right) sees.
FrameRect eyeRect(const VideoLayout& l, int eye);
// The same in pixels of a w x h texture, with y from the bottom as OpenGL
// counts. Where the frame is split the rectangle leaves out `kEyeInset`
// pixels at both ends, so neither filtering nor the video's coarser colour
// planes bring in the other eye; both eyes lose the same, which keeps
// their pictures in register.
struct PixelRect {
  int x = 0, y = 0, w = 0, h = 0;
};
constexpr int kEyeInset = 2;
PixelRect eyePixels(const VideoLayout& l, int eye, int w, int h);
// Width over height of one eye's picture, as it should look, in a frame
// that shows as `frameAspect`. A sphere's is the shape of its map, for
// places that can only show it flat.
float eyeAspect(const VideoLayout& l, float frameAspect);

// A short name to store and to use in scripts: "flat", "sbs-half",
// "sbs-full", "tb-half", "tb-full", "180", "180-sbs", "180-tb", "360",
// "360-sbs", "360-tb", with "-swap" after it when the eyes are swapped.
std::string layoutId(const VideoLayout& l);
bool layoutFromId(const std::string& id, VideoLayout& out);
// For the viewer: "180, side by side".
std::string layoutTitle(const VideoLayout& l);
// Every layout to choose from, in the order the player lists them, with
// the eyes not swapped.
const std::vector<VideoLayout>& allLayouts();

// What one source says about the layout; a part it does not name is empty.
struct LayoutHints {
  std::optional<Projection> projection;
  std::optional<StereoPacking> packing;
  std::optional<bool> squeezed;
  bool swapEyes = false;
  // The name speaks of VR or a headset ("studiovr", "oculusrift") without
  // a number of degrees. Counts only when the frame has a sphere's shape.
  bool vr = false;
  bool any() const { return projection || packing; }
};

// From a file's name (with or without its folder and ending) or a title.
// "180" and "360" count only beside a packing or "VR", so a title that
// merely holds the number stays flat.
LayoutHints layoutFromName(const std::string& name);
// From the stereo mode in the file, as mpv names it ("sbs2l", "ab2r").
// mpv says "mono" for a file with no mark too, so that says nothing.
LayoutHints layoutFromStereoMode(const std::string& mode);

enum class LayoutSource { Default, Name, File, Choice };

struct ResolvedLayout {
  VideoLayout layout;
  LayoutSource source = LayoutSource::Default;
};

// The viewer's choice (a layout id, "" for none) wins; then what the file
// says about itself; the name fills in what the file does not say. Where
// nothing says whether flat 3D is squeezed, or how a sphere is packed, the
// frame's shape decides (0: not known yet). A name that only speaks of VR
// is taken as 180 degrees in a 2:1 or 1:2 frame, as 180 degree video for
// headsets comes, and as 360 degrees top and bottom in a square one.
ResolvedLayout resolveLayout(const std::string& choice, const std::string& stereoMode, const std::string& name,
                             float frameAspect);

// What the player's switches make of the layout in use. `found` is what
// the app works out with no pick.
// Flat, 180 or 360: the eyes' packing follows the frame's shape, so one
// press is enough for most files.
VideoLayout withProjection(const VideoLayout& now, Projection p, const VideoLayout& found, float frameAspect);
// One picture, side by side, or top and bottom, on the same projection.
VideoLayout withPacking(const VideoLayout& now, StereoPacking s, float frameAspect);

}  // namespace mt
