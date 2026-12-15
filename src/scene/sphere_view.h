// Where a 180 or 360 degree video and the player's panels sit while there
// is no screen. The video only turns: its middle faces the way the viewer
// looked when it started, until a recenter, and its horizon stays level.
// The panels (controls, subtitles) float in front at the distance of the
// default screen and come round, level, when the viewer has turned away
// from them.
#pragma once

#include "core/math.h"

namespace mt {

class SphereView {
 public:
  static constexpr float kZone = radians(25);  // panels may sit this far off center
  static constexpr float kMoveZone = 0.25f;    // m the head may move before they come along
  static constexpr float kGlide = 0.3f;        // s, time constant of the way back

  // The video and the panels in front, `front` being the way the viewer
  // faces (its height does not count).
  void start(const Pose& head, Vec3 front);
  void recenter(const Pose& head) { start(head, head.forward()); }
  // One step. With nothing shown the panels keep to the head, so they
  // open in front. Opening the controls brings them in front; while they
  // are open they hold still to be pointed at. True while they move.
  bool update(const Pose& head, float dt, bool controlsShown, bool subtitleShown);

  // World direction of the video's middle, as a turn from -Z.
  Quat turn() const { return Quat::axisAngle({0, 1, 0}, yaw_); }
  // What the panels hang on, in place of the screen's anchor.
  Pose anchor() const { return {pos_, Quat::axisAngle({0, 1, 0}, panelYaw_)}; }
  float yaw() const { return yaw_; }
  float panelYaw() const { return panelYaw_; }

 private:
  float yaw_ = 0, panelYaw_ = 0;
  Vec3 pos_;
  bool gliding_ = false, controlsWere_ = false;
};

}  // namespace mt
