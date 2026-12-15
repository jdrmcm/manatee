// The video screen: where it sits, its size, curve and roll, and the math
// for grabbing, resizing, turning, pushing and pulling it. Placement is
// stored relative to the anchor (a level pose: the head's position and
// yaw; pinned, it also takes the head's pitch), so a recenter brings the
// screen back in front without changing its distance or size.
//
// The screen always faces the viewer and stays level: its orientation is
// worked out from its center, the viewer and its roll every time
// (faceViewer), never carried over from the hand, so no tilt can creep in. Roll only changes
// through the turn handles, in 15 degree steps.
#pragma once

#include <optional>

#include "core/config.h"
#include "core/math.h"

namespace mt {

struct ScreenPlacement {
  Vec3 center{0, 0, -2.4f};  // anchor space, meters
  Quat orientation;          // faceViewer(center - viewer, roll); faces local +Z, toward the viewer
  float width = 2.8f;
  bool curved = false;
  float roll = 0;            // radians, about the line of sight, counter-clockwise as seen
  // Anchor space: the point the screen faces, the head as it was at the
  // last move. The head is seldom at the anchor's origin (a lean, a pinned
  // home off to one side). Not saved: a loaded screen faces the origin.
  Vec3 viewer;

  // Orientation from the center, the viewer and the roll.
  void face();
  // Keeps the width within the size limits for the screen's distance from
  // the viewer (ScreenManipulator::clampWidth).
  void clampSize();
  // Settings keys screen.x, .y, .z, .width, .curved, .roll. Loading drops
  // the orientation older versions saved (screen.qx to .qw): it could
  // hold a slight tilt.
  void save(Config& c) const;
  void load(Config& c);
};

// Roll in steps of this, with 0 easy to find (kRollZero each side of it).
constexpr float kRollStep = radians(15);
constexpr float kRollZero = radians(10);
// The roll a turn of `raw` radians snaps to, in -pi..pi.
float snapRoll(float raw);

// Anchor from a head pose: head position, yaw only. When the head looks
// steeply up (lying down), the crown direction decides the yaw instead.
Pose anchorFromHead(const Pose& head);

struct SurfaceHit {
  float t = 0;       // distance along the ray
  Vec2 local;        // meters from the screen center: x along the surface, y up
  Vec3 point;        // world
};

// World-space shape of the screen for one frame.
struct ScreenGeometry {
  Pose pose;            // center of the screen surface
  float width = 0, height = 0;
  float curve = 0;      // 0 flat .. 1 fully curved
  float radius = 0;     // cylinder radius when curve > 0

  // `aspect` is the picture's width over height. Wide pictures keep the
  // placement's width; a portrait one (aspect < 1) keeps the height of a
  // 16:9 screen that wide and narrows.
  static ScreenGeometry make(const ScreenPlacement& p, const Pose& anchor, float aspect, float curveAmount);
  bool flat() const { return curve < 0.001f; }
  float centralAngle() const { return flat() ? 0 : width / radius; }
  // Point on the surface at local (x, y), and the normal there (toward the viewer).
  Vec3 point(float x, float y) const;
  Vec3 normal(float x) const;
  // Ray hit within the surface grown by `margin` meters on every side.
  std::optional<SurfaceHit> hit(const Ray& ray, float margin = 0) const;
  // Size of the corner grab zones, meters.
  float cornerZone() const;
  // The handles at each corner lie outside the picture, so the picture's
  // own corners stay clickable: a resize zone from the corner outward
  // (and a little way along both edges, outside), and beyond it a ring for
  // turning the screen. `grow` > 1 widens both (a corner already under the
  // ray keeps it a little longer). Inside the picture there is never a
  // handle.
  struct Handle {
    int corner = -1;  // 0..3 (TL, TR, BR, BL), -1 for none
    bool rotate = false;
  };
  Handle handleAt(Vec2 local, float grow = 1) const;
  // How far past the edges the handles reach, meters (a hit margin).
  float handleReach(float grow = 1) const;
  // Where the zones end, in cornerZone() units from the corner.
  static constexpr float kResizeOut = 0.9f, kRotateOut = 2.1f, kAlongEdge = 1.0f;
};

class ScreenManipulator {
 public:
  enum class Mode { None, Move, Resize, Rotate };
  Mode mode() const { return mode_; }
  int corner() const { return corner_; }

  // `ray` is in world space; `anchor` maps anchor space to world.
  void beginMove(const ScreenPlacement& p, const Pose& anchor, const Ray& ray, float hitT);
  // `eye` is the head (the point between the eyes) in world space: the
  // screen turns to face it. `stickPush` > 0 pushes away, < 0 pulls in
  // (thumbstick), per second. `notches` is a one-off push in steps (mouse
  // wheel).
  void updateMove(ScreenPlacement& p, const Pose& anchor, const Ray& ray, Vec3 eye, float stickPush, float dt,
                  float notches = 0);
  void beginResize(const ScreenPlacement& p, const ScreenGeometry& g, int corner, Vec2 hitLocal);
  void updateResize(ScreenPlacement& p, const ScreenGeometry& g, const Ray& ray);
  // Turning by a ring beyond a corner: the screen turns in its own plane
  // as the ray goes round its center, in kRollStep steps. Returns true when
  // the roll moved to another step.
  void beginRotate(const ScreenPlacement& p, const ScreenGeometry& g, Vec2 hitLocal);
  bool updateRotate(ScreenPlacement& p, const Ray& ray);
  void end() { mode_ = Mode::None; }

  static constexpr float kMinDistance = 0.5f, kMaxDistance = 30.0f;
  static constexpr float kMinWidth = 0.3f, kMaxWidth = 40.0f;
  // The screen's width in view stays between these angles, seen from the
  // viewer as a flat screen would be (2 atan(width / 2 / distance)). The
  // player's panels keep their angular size, so a narrower screen could
  // not hold them: at 30 degrees the controls (about 24) still fit over
  // the picture. At 100 degrees the bottom of a 16:9 picture lies 34
  // degrees below its middle and what hangs under it stays in reach. A
  // screen pushed away grows to keep the smallest angle; one pulled in
  // shrinks to keep the largest.
  static constexpr float kMinAngle = radians(30), kMaxAngle = radians(100);
  static float minWidthAt(float distance);
  static float maxWidthAt(float distance);
  static float clampWidth(float width, float distance);

 private:
  Mode mode_ = Mode::None;
  // Move
  float dist_ = 0;  // from the ray's origin to the grabbed point
  Vec3 offsetLocal_;
  // Resize
  int corner_ = 0;
  Vec2 grabDelta_, half0_;
  float width0_ = 0;  // the placement width at the press
  ScreenGeometry geom0_;
  // Rotate: the roll at the press, the ray's angle round the center then
  // and last frame, and how far it has gone round (radians, unwrapped).
  float roll0_ = 0, lastAngle_ = 0, turned_ = 0;
};

// Eases the screen shown toward the target by `k` (0..1): center, width,
// roll and viewer. The orientation always comes from the shown center and
// viewer, never eased on its own, so the screen faces the viewer where it
// is drawn. `followViewer` (a drag and its settle) takes the target's
// viewer at once, the head as it is now. True while it still moves.
bool easeShown(ScreenPlacement& shown, const ScreenPlacement& target, float k, bool followViewer);

// Rotation that makes a screen at `center` face the anchor origin exactly
// (yaw and pitch toward it), level, then turned by `roll` in its own plane.
// For a viewer elsewhere, pass the center less the viewer.
Quat faceViewer(Vec3 center, float roll = 0);

}  // namespace mt
