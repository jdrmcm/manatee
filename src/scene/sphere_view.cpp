#include "scene/sphere_view.h"

#include <cmath>

#include "scene/tracking.h"

namespace mt {

void SphereView::start(const Pose& head, Vec3 front) {
  yaw_ = panelYaw_ = yawOf(front);
  pos_ = head.position;
  gliding_ = false;
}

bool SphereView::update(const Pose& head, float dt, bool controlsShown, bool subtitleShown) {
  Vec3 f = head.forward();
  // Looking almost straight up or down says nothing about the yaw.
  float headYaw = std::fabs(f.y) > 0.95f ? panelYaw_ : yawOf(f);
  float off = wrapAngle(headYaw - panelYaw_);
  float moved = length(head.position - pos_);
  bool opened = controlsShown && !controlsWere_;
  controlsWere_ = controlsShown;
  if (!controlsShown && !subtitleShown) {
    panelYaw_ = headYaw;
    pos_ = head.position;
    gliding_ = false;
    return false;
  }
  if (opened || (!controlsShown && (std::fabs(off) > kZone || moved > kMoveZone))) gliding_ = true;
  if (!gliding_) return false;
  float k = 1 - std::exp(-dt / kGlide);
  panelYaw_ = wrapAngle(panelYaw_ + off * k);
  pos_ = pos_ + (head.position - pos_) * k;
  if (std::fabs(off) < radians(1) && moved < 0.02f) gliding_ = false;
  return gliding_;
}

}  // namespace mt
