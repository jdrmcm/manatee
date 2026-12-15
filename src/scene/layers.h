// What the app hands a front end each frame: textures with placements
// (compositor layers in XR) and the overlay drawn on top (rays, cursors,
// screen handles).
#pragma once

#include <memory>
#include <vector>

#include "core/math.h"
#include "gfx/painter.h"
#include "gfx/shader.h"
#include "scene/screen.h"
#include "video/video_layout.h"

namespace mt {

// A texture the app draws into. In XR mode this is usually an OpenXR
// swapchain; on the desktop it is a plain texture.
class Surface {
 public:
  virtual ~Surface() = default;
  virtual const RenderTarget& begin() = 0;  // acquire an image and bind nothing
  virtual void end() = 0;                   // release it
  // Texture the scene renderer may sample, or 0 if the surface is only
  // shown by the compositor.
  virtual GLuint sampleTexture() const = 0;
  // What the surface last showed, for debug captures. For a compositor
  // layer that is the image released last.
  virtual GLuint shownTexture() const { return sampleTexture(); }
  // The swapchain image begin() returned, or -1 for a plain texture.
  virtual int imageIndex() const { return -1; }
  int width = 0, height = 0;
};

class SurfaceFactory {
 public:
  virtual ~SurfaceFactory() = default;
  // `sampled`: the app itself will draw this texture into a projection view.
  virtual std::unique_ptr<Surface> createSurface(int w, int h, bool sampled, const char* name) = 0;
  // False when curved layers must be drawn as meshes in the projection view.
  virtual bool supportsCylinderLayers() const = 0;
  // True when the environment can fade to the real world (XR: the
  // ALPHA_BLEND blend mode; desktop: a stand-in picture).
  virtual bool supportsPassthrough() const { return false; }
  // True when the front end can darken the world behind the scene with a
  // black layer of its own (the SteamVR overlay's background dim, see
  // SceneFrame::backgroundDim).
  virtual bool supportsBackgroundDim() const { return false; }
  // True when each eye can see a picture of its own and the app draws the
  // view behind the layers: 3D and 180/360 video. False in the SteamVR
  // overlay, which shows one flat picture to both eyes.
  virtual bool supportsImmersive() const { return true; }
};

struct Layer {
  enum class Shape { Quad, Cylinder };
  Surface* surface = nullptr;
  Shape shape = Shape::Quad;
  Pose pose;            // quad: center, facing +Z. cylinder: see ScreenGeometry
  float width = 0, height = 0;
  float radius = 0;     // cylinder
  bool inProjection = false;  // drawn by the app into the projection view
  bool blend = true;    // premultiplied alpha
  // Whether pointer hits count, and where: a fraction of the texture from
  // the top left (x, y, w, h). A panel takes hits only in its box. The
  // SteamVR overlay uses this so the laser passes through the rest.
  bool interactive = true;
  float hitX = 0, hitY = 0, hitW = 1, hitH = 1;
  bool screen = false;  // the screen (video or library), not a panel
  // Flat 3D video: the surface holds a picture for each eye, and each eye
  // sees its own (eyePixels).
  VideoLayout layout;
};

struct OverlayShape {
  enum class Kind { RoundRect, Disc, Ray, Arc } kind = Kind::RoundRect;
  Pose pose;      // center; the shape lies in the local XY plane
  Vec2 size;      // meters
  float radius = 0;  // corners; for an arc, its radius (width is its thickness)
  float aperture = 0;  // arc: half its angle about local +X, radians
  Color color;
  Vec3 a, b;      // ray endpoints
  float width = 0;
  // Shapes with the same group (>= 0) share one compositor layer in XR (the
  // two arms of a corner handle); they must share an orientation. Each
  // group is also a fixed key for the handle's own overlay in overlay mode.
  int group = -1;
};

// A short buzz on a controller: the pointer's id (0 left, 1 right).
struct HapticPulse {
  int pointer = -1;
  float amplitude = 0.3f;  // 0..1
  float seconds = 0.01f;
};

struct SceneFrame {
  std::vector<Layer> layers;          // back to front
  std::vector<OverlayShape> overlay;  // drawn over all layers
  std::vector<HapticPulse> haptics;   // to play now, where the device can
  // The environment: a panorama on a sphere far behind everything (GL
  // texture, 0 for Void), turned by its own yaw on top of the room's, at
  // `panoramaLevel` brightness (linear; 0 hides it).
  unsigned panorama = 0;
  float panoramaYaw = 0;
  float panoramaLevel = 0;
  float passthrough = 0;              // 0 the environment .. 1 the real world
  float backgroundDim = 0;                // overlay mode: black behind everything, 0 off .. 1 black
  Pose room;                          // how the environment is turned (runtime space)
  // A 180 or 360 degree video: drawn around the viewer in place of the
  // environment, at infinity, with `sphereTurn` the way its middle faces.
  Surface* sphere = nullptr;
  VideoLayout sphereLayout;
  Quat sphereTurn;
  // How much of all this shows: 1 normally, down to 0 while the XR
  // session lacks input focus (see FocusFade). Everything above fades
  // together, the environment included.
  float shown = 1;
  // True when the environment draws nothing (black, no passthrough): an XR
  // front end can skip the projection layer.
  bool environmentEmpty() const {
    return !sphere && (panorama == 0 || panoramaLevel <= 0.001f) && passthrough <= 0.001f;
  }
};

}  // namespace mt
