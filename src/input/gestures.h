// Turns raw button and ray input into what the app wants: a button that
// means one thing on a tap and another when held, and a pointer ray that
// is steady without lagging (a 1 euro filter on its direction).
#pragma once

#include <cstdint>

#include "core/math.h"
#include "input/input.h"

namespace mt {

// A tap (released before `holdAfter`) or a hold (fires once at
// `holdAfter` while still down).
class TapHold {
 public:
  explicit TapHold(double holdAfter = 0.5) : holdAfter_(holdAfter) {}
  enum class Event { None, Tap, Hold };
  Event update(bool down, double now);
  bool down() const { return down_; }

 private:
  double holdAfter_;
  bool down_ = false, held_ = false;
  double since_ = 0;
};

// Pointer and screen smoothing, all in one place. Everything is time
// based, so it feels the same at 72 and 120 Hz.
namespace smoothing {
// 1 euro filter on the ray direction: cutoff while still (Hz) and its
// rise per radian/s of motion.
constexpr float kDirMinCutoff = 1.2f, kDirBeta = 0.9f;
// 1 euro filter on the ray origin and the controller position: Hz while
// still, rise per m/s.
constexpr float kPosMinCutoff = 1.0f, kPosBeta = 20.0f;
// The screen follows a drag (move, resize, turn) with this time constant,
// in seconds: within 5% of the target in about 75 ms, exactly on it once
// it settles.
constexpr float kDragEase = 0.025f;
// After a trigger press the ray stays where it was for this long (s),
// unless the hand turns further than kClickHoldDeg, so pulling the
// trigger does not nudge a slider or start a drag.
constexpr float kClickHold = 0.15f, kClickHoldDeg = 2.0f;
}  // namespace smoothing

// Smooths a ray direction: strong smoothing while the hand is almost still
// (no tremor on the cursor), little while it moves (no lag).
class RayFilter {
 public:
  float minCutoff = smoothing::kDirMinCutoff;  // Hz while still
  float beta = smoothing::kDirBeta;            // cutoff rise per radian/s of motion
  Vec3 update(Vec3 dir, float dt);
  void reset() { started_ = false; }

 private:
  bool started_ = false;
  Vec3 value_, rate_;
};

// The same 1 euro filter on a point (a ray's origin, a controller's
// position).
class PointFilter {
 public:
  float minCutoff = smoothing::kPosMinCutoff;  // Hz while still
  float beta = smoothing::kPosBeta;            // cutoff rise per m/s
  Vec3 update(Vec3 p, float dt);
  void reset() { started_ = false; }

 private:
  bool started_ = false;
  Vec3 value_, rate_;
};

// Tilts a ray up about the controller's own X axis (or the world's, if
// that is unknown), so a hand resting low can still point at the screen.
Vec3 tiltRay(Vec3 dir, Vec3 right, float degreesUp);

// The ray tilt toggle: while on, controller rays point kDegrees higher than
// the controller does. Hands and the mouse keep their rays. The angle eases
// in and out so the ray does not jump.
class RayTilt {
 public:
  static constexpr float kDegrees = 30;
  bool on() const { return on_; }
  void set(bool on) { on_ = on; }
  void toggle() { on_ = !on_; }
  // Jumps to the target angle (at start).
  void snap() { angle_ = on_ ? kDegrees : 0; }
  // Moves the angle toward its target. True while it moves.
  bool step(float dt);
  float angle() const { return angle_; }
  void apply(PointerState& p) const;

 private:
  bool on_ = false;
  float angle_ = 0;
};

// Turns `dir` by a random angle of up to `degrees` (scripts: a shaky hand).
// `state` holds the random generator.
Vec3 shake(Vec3 dir, float degrees, uint32_t& state);

}  // namespace mt
