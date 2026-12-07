// The video screen: where it sits, its size and curve, and the math for
// grabbing, resizing, pushing and pulling it. Placement is stored relative
// to the anchor (the head pose at the last recenter), so a recenter brings
// the screen back in front without changing its distance or size.
#pragma once

#include <optional>

#include "core/config.h"
#include "core/math.h"

namespace mt {

enum class Preset { Seat, Cinema, Bed };

struct ScreenPlacement {
  Vec3 center{0, 0, -2.4f};  // anchor space, meters
  Quat orientation;          // screen faces local +Z, toward the viewer
  float width = 2.8f;
  bool curved = false;

  void save(Config& c) const;
  void load(const Config& c);
};

ScreenPlacement presetPlacement(Preset p, bool curved);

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
  // Corner index 0..3 (TL, TR, BR, BL) if `local` is in a corner zone, else -1.
  int cornerAt(Vec2 local) const;
};

class ScreenManipulator {
 public:
  enum class Mode { None, Move, Resize };
  Mode mode() const { return mode_; }
  int corner() const { return corner_; }

  // `ray` is in world space; `anchor` maps anchor space to world.
  void beginMove(const ScreenPlacement& p, const Pose& anchor, const Ray& ray, float hitT);
  // `stickPush` > 0 pushes away, < 0 pulls in (thumbstick), per second.
  // `notches` is a one-off push in steps (mouse wheel).
  void updateMove(ScreenPlacement& p, const Pose& anchor, const Ray& ray, float stickPush, float dt,
                  float notches = 0);
  void beginResize(const ScreenPlacement& p, const ScreenGeometry& g, int corner, Vec2 hitLocal);
  void updateResize(ScreenPlacement& p, const ScreenGeometry& g, const Ray& ray);
  void end() { mode_ = Mode::None; }

  static constexpr float kMinDistance = 0.5f, kMaxDistance = 30.0f;
  static constexpr float kMinWidth = 0.3f, kMaxWidth = 40.0f;
  static constexpr float kHandGain = 2.5f;  // extra push/pull per meter of hand motion

 private:
  Mode mode_ = Mode::None;
  // Move
  float dist0_ = 0, distScale_ = 1;
  Vec3 origin0_, dir0_, offsetLocal_;
  // Resize
  int corner_ = 0;
  Vec2 grabDelta_, half0_;
  float width0_ = 0;  // the placement width at the press
  ScreenGeometry geom0_;
};

// Rotation that makes a screen at `center` face the anchor origin.
Quat faceViewer(Vec3 center, Quat current);

}  // namespace mt
