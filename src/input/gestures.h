// Turns raw button and ray input into what the app wants: a button that
// means one thing on a tap and another when held, and a pointer ray that
// is steady without lagging (a 1 euro filter on its direction).
#pragma once

#include <cstdint>

#include "core/math.h"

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

// Smooths a ray direction: strong smoothing while the hand is almost still
// (no tremor on the cursor), little while it moves (no lag).
class RayFilter {
 public:
  float minCutoff = 1.2f;  // Hz while still
  float beta = 0.9f;       // cutoff rise per radian/s of motion
  Vec3 update(Vec3 dir, float dt);
  void reset() { started_ = false; }

 private:
  bool started_ = false;
  Vec3 value_, rate_;
};

// Tilts a ray up about the controller's own X axis (or the world's, if
// that is unknown), so a hand resting low can still point at the screen.
Vec3 tiltRay(Vec3 dir, Vec3 right, float degreesUp);

// Turns `dir` by a random angle of up to `degrees` (scripts: a shaky hand).
// `state` holds the random generator.
Vec3 shake(Vec3 dir, float degrees, uint32_t& state);

}  // namespace mt
