// Simulated tracking faults for headless runs: what a runtime might report
// for the head when position tracking drifts, jumps, drops out or returns
// NaNs, and when a vehicle turns under a still head. The desktop front end
// feeds the result to the app and renders from where the runtime would.
#pragma once

#include <string>
#include <vector>

#include "scene/tracking.h"

namespace mt {

class TrackingSim {
 public:
  struct Out {
    TrackedPose reported;  // what the app is given
    Pose render;           // what the compositor would draw from
  };
  Out apply(const Pose& clean, double now);

  // Position slides by `by` over `seconds`, flagged as not tracked; it
  // stays there afterwards.
  void drift(Vec3 by, double seconds, double now);
  // Position jumps by `by` at once, still flagged as tracked.
  void jump(Vec3 by);
  // Position offset back to zero at once (the runtime found its place).
  void snap() { offset_ = {}; driftLeft_ = 0; }
  // Position invalid for `seconds`; garbage values meanwhile.
  void lose(double seconds, double now) { lostUntil_ = now + seconds; }
  // NaN position and orientation for `seconds`.
  void nans(double seconds, double now) { nanUntil_ = now + seconds; }
  // The vehicle turns `degrees` over `seconds`: the reported yaw drifts.
  void turn(float degrees, double seconds, double now);
  void clear() { *this = TrackingSim{}; }
  // A script `fault` command: drift, jump, snap, lost, nan, turn, clear.
  // False if the kind is unknown.
  bool command(const std::vector<std::string>& args, double now);

 private:
  Vec3 offset_, driftRate_;
  double driftLeft_ = 0, lastNow_ = -1;
  double lostUntil_ = -1, nanUntil_ = -1;
  float yaw_ = 0, yawRate_ = 0;
  double turnLeft_ = 0;
  Pose lastRender_;
  bool haveRender_ = false;
};

}  // namespace mt
