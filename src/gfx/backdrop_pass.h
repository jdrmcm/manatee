// What lies behind a panel, blurred: the glass styles draw it as the
// panel's own background (ui/style.h, Backdrop).
//
// Panels are compositor layers of their own, so nothing can blur what the
// compositor puts behind them. Instead this looks the panorama up in the
// direction from the eye through each point of the panel, far blurred
// (many taps at a coarse mip level), and draws it into a small texture the
// panel samples. The screen, where it is behind the panel, comes out as a
// dark smoke. A few pixels per degree are plenty for a picture this soft,
// so the texture is small and quick to make; the app makes it again when
// the panel redraws.
#pragma once

#include <unordered_map>

#include "core/math.h"
#include "gfx/shader.h"

namespace mt {

struct BehindView {
  // The panel: a quad (radius 0) or part of a cylinder, as layers are.
  Pose pose;
  float width = 0, height = 0, radius = 0;
  Vec3 eye;
  // The environment: a panorama texture (0 for none) at `level`, turned
  // by `toPano` (world to panorama directions), faded to the room by
  // `passthrough`.
  unsigned panorama = 0;
  int panoramaWidth = 0;
  float level = 0;
  Quat toPano;
  float passthrough = 0;
  // The screen behind the panel, if any (a flat quad is close enough).
  bool occluder = false;
  Pose occluderPose;
  float occluderWidth = 0, occluderHeight = 0;
};

class BackdropPass {
 public:
  bool init();
  // Draws what is behind the panel into a texture kept for `key` and
  // returns it. Changes the bound framebuffer.
  unsigned render(const void* key, int w, int h, const BehindView& v);
  void forget(const void* key);

 private:
  Program prog_;
  GLuint vao_ = 0;
  std::unordered_map<const void*, RenderTarget> targets_;
};

}  // namespace mt
