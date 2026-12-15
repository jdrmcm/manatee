// Draws the 3D view: the environment, layers drawn as meshes (all of them on
// the desktop, only the ones the XR compositor cannot show in XR) and the
// overlay of rays, cursors and handles. `eyeIndex` (0 left, 1 right)
// picks the picture in 3D video.
#pragma once

#include "gfx/shader.h"
#include "scene/layers.h"

namespace mt {

Mat4 invert(const Mat4& m);

class SceneRenderer {
 public:
  bool init();
  void drawEnvironment(const Mat4& view, const Mat4& proj, Vec3 eye, const SceneFrame& f);
  // Desktop: passthrough shows a grey stand-in instead of writing alpha.
  void setSimulatePassthrough(bool on) { simulatePassthrough_ = on; }
  // A 180 or 360 degree video around the viewer, black where it ends.
  void drawSphere(const Mat4& view, const Mat4& proj, Vec3 eye, const SceneFrame& f, int eyeIndex);
  void drawLayer(const Layer& l, const Mat4& viewProj, int eyeIndex = 0);
  // XR captures: draw compositor layers from their last shown image too.
  void setDrawShown(bool on) { drawShown_ = on; }
  void drawOverlay(const std::vector<OverlayShape>& shapes, const Mat4& viewProj, Vec3 eye);
  // Environment or 180/360 video, then layers (all, or only inProjection
  // ones), then the overlay when `allLayers` is set.
  void drawView(const SceneFrame& f, const Mat4& view, const Mat4& proj, Vec3 eye, bool allLayers,
                int eyeIndex = 0);
  // Multiplies everything in the bound framebuffer, alpha included, by
  // `keep`: premultiplied colour fades toward nothing.
  void fade(float keep);
  // Draws a linear-light texture to the bound framebuffer, encoded as sRGB.
  void encodeToDisplay(GLuint linearTexture);

 private:
  GLuint textureOf(const Surface* s) const;
  Program env_, sphere_, surface_, overlay_, blit_;
  GLuint emptyVao_ = 0, gridVao_ = 0, gridVbo_ = 0, overlayVao_ = 0, overlayVbo_ = 0;
  int gridCount_ = 0;
  bool simulatePassthrough_ = false;
  bool drawShown_ = false;
};

}  // namespace mt
