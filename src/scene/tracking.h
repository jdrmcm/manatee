// Head tracking that the screen can trust. The runtime's head pose comes in
// with its validity flags; out comes a head pose that never jumps, plus the
// offset between the app's world and the runtime's (layers are placed in the
// app's world and moved by the offset when they go to the compositor).
//
// - Positions that are invalid, only inferred, not finite, or that move
//   faster than a head can are not trusted: the head holds still and the
//   offset absorbs the difference, so the screen keeps its place in view.
// - When position comes back the offset eases out if it is small (drift
//   during a dropout); a large one stays (the runtime moved its origin).
// - Orientation-only mode (plane mode, or position bad for a few seconds)
//   pins the head to one point: the screen keeps a fixed distance from the
//   eyes whatever the runtime thinks the position is.
// - In plane mode, YawFollow brings the screen back in front after a slow
//   drift (a vehicle turning) once the head has been steady for a while.
#pragma once

#include "core/math.h"

namespace mt {

struct TrackedPose {
  Pose pose;
  bool orientationValid = true, positionValid = true;
  bool orientationTracked = true, positionTracked = true;
};

class HeadStabilizer {
 public:
  static constexpr float kMaxSpeed = 3.0f;          // m/s; faster is a tracking jump
  static constexpr float kMaxTurnRate = 1500.0f;     // degrees/s; faster is a glitch
  static constexpr float kFallbackAfter = 3.0f;      // s of bad position before orientation-only
  static constexpr float kFallbackRecover = 5.0f;    // s of good position before leaving it
  static constexpr float kEaseOutLimit = 0.30f;      // m; larger offsets stay
  static constexpr float kEaseOutSpeed = 0.12f;      // m/s at most while easing out

  void update(const TrackedPose& raw, float dt);

  const Pose& head() const { return head_; }
  // Add to app-world positions to get runtime positions.
  Vec3 offset() const { return offset_; }
  bool orientationOnly() const { return planeMode_ || fallback_; }
  // Position lost for a while outside plane mode.
  bool fallback() const { return fallback_; }
  bool positionTrusted() const { return trusted_; }
  void setPlaneMode(bool on);
  bool planeMode() const { return planeMode_; }
  // The pose the runtime most likely renders from (last finite, valid one).
  const Pose& runtimeHead() const { return runtime_; }
  int rejectedJumps() const { return jumps_; }
  // Scripts: pass the runtime's pose straight through, to compare.
  void setBypass(bool on) { bypass_ = on; }

 private:
  Pose head_, runtime_;
  Vec3 offset_;
  Vec3 lastRaw_;
  bool started_ = false, haveRaw_ = false;
  bool trusted_ = true;
  bool planeMode_ = false, fallback_ = false;
  float badFor_ = 0, goodFor_ = 0;
  bool easeOut_ = false;
  bool following_ = false;  // head position follows the runtime's
  float sincePos_ = 0, sinceQ_ = 0;
  bool easingQ_ = false;
  // Orientation glitch handling
  Quat lastRawQ_;
  float glitchFor_ = 0;
  int jumps_ = 0;
  bool bypass_ = false;
};

// Lazy recenter for plane mode. Feed the yaw of the head and of the screen
// (radians, world) each frame; it says when to bring the screen back.
class YawFollow {
 public:
  float zone = radians(22);         // the screen may sit this far off center
  float steadyRate = radians(12);   // slower than this counts as sitting still
  float fastRate = radians(35);     // faster than this is looking around on purpose
  float dwell = 2.5f;               // seconds steady and out of zone, after a slow drift
  float dwellAfterLook = 8.0f;      // same, after looking around on purpose

  // True on the frame the screen should glide back in front.
  bool update(float headYaw, float screenYaw, float dt);
  void reset();
  float offCenter() const { return off_; }

 private:
  bool started_ = false;
  float lastHead_ = 0, rate_ = 0, off_ = 0;
  float timer_ = 0;
  bool deliberate_ = false;
};

// Signed difference a - b wrapped to -pi..pi.
float wrapAngle(float a);
// Yaw (radians, about +Y) of a direction; 0 looks down -Z.
float yawOf(Vec3 dir);
bool finite(const Pose& p);

}  // namespace mt
