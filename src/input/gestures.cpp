#include "input/gestures.h"

#include <cmath>

namespace mt {

TapHold::Event TapHold::update(bool down, double now) {
  Event e = Event::None;
  if (down && !down_) {
    since_ = now;
    held_ = false;
  } else if (down && !held_ && now - since_ >= holdAfter_) {
    held_ = true;
    e = Event::Hold;
  } else if (!down && down_ && !held_) {
    e = Event::Tap;
  }
  down_ = down;
  return e;
}

static float alpha(float cutoff, float dt) {
  float tau = 1.0f / (2 * kPi * cutoff);
  return 1.0f / (1.0f + tau / std::max(dt, 1e-4f));
}

Vec3 RayFilter::update(Vec3 dir, float dt) {
  dir = normalize(dir);
  if (!started_ || !(dt > 0)) {
    started_ = true;
    value_ = dir;
    rate_ = {};
    return dir;
  }
  Vec3 raw = (dir - value_) / dt;
  rate_ = lerp(rate_, raw, alpha(1.0f, dt));
  float cutoff = minCutoff + beta * length(rate_);
  value_ = normalize(lerp(value_, dir, alpha(cutoff, dt)));
  return value_;
}

Vec3 PointFilter::update(Vec3 p, float dt) {
  if (!started_ || !(dt > 0)) {
    started_ = true;
    value_ = p;
    rate_ = {};
    return p;
  }
  Vec3 raw = (p - value_) / dt;
  rate_ = lerp(rate_, raw, alpha(1.0f, dt));
  float cutoff = minCutoff + beta * length(rate_);
  value_ = lerp(value_, p, alpha(cutoff, dt));
  return value_;
}

Vec3 tiltRay(Vec3 dir, Vec3 right, float degreesUp) {
  if (degreesUp == 0) return dir;
  Vec3 axis = length(right) > 0.5f ? right : cross(dir, Vec3{0, 1, 0});
  if (length(axis) < 1e-4f) return dir;
  return normalize(Quat::axisAngle(axis, radians(degreesUp)).rotate(dir));
}

bool RayTilt::step(float dt) {
  float target = on_ ? kDegrees : 0;
  if (angle_ == target) return false;
  angle_ += (target - angle_) * (1.0f - std::exp(-std::max(dt, 0.0f) / 0.07f));
  if (std::fabs(target - angle_) < 0.05f) angle_ = target;
  return true;
}

void RayTilt::apply(PointerState& p) const {
  if (p.source != PointerSource::Controller || angle_ == 0) return;
  p.ray.dir = tiltRay(p.ray.dir, p.right, angle_);
}

Vec3 shake(Vec3 dir, float deg, uint32_t& state) {
  auto rnd = [&] {
    state = state * 1664525u + 1013904223u;
    return float(state >> 8) / float(1u << 24) * 2 - 1;
  };
  Vec3 up = std::fabs(dir.y) > 0.9f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
  Vec3 a = normalize(cross(dir, up)), b = cross(a, dir);
  float k = std::tan(radians(deg));
  return normalize(dir + a * (rnd() * k) + b * (rnd() * k));
}

}  // namespace mt
