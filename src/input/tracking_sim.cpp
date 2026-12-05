#include "input/tracking_sim.h"

#include <cmath>

namespace mt {

void TrackingSim::drift(Vec3 by, double seconds, double now) {
  driftLeft_ = std::max(seconds, 0.01);
  driftRate_ = by / float(driftLeft_);
}

void TrackingSim::jump(Vec3 by) { offset_ += by; }

void TrackingSim::turn(float degrees, double seconds, double now) {
  turnLeft_ = std::max(seconds, 0.01);
  yawRate_ = radians(degrees) / float(turnLeft_);
}

TrackingSim::Out TrackingSim::apply(const Pose& clean, double now) {
  double dt = lastNow_ < 0 ? 0 : std::max(0.0, now - lastNow_);
  lastNow_ = now;
  bool drifting = driftLeft_ > 0;
  if (drifting) {
    double step = std::min(dt, driftLeft_);
    offset_ += driftRate_ * float(step);
    driftLeft_ -= step;
  }
  if (turnLeft_ > 0) {
    double step = std::min(dt, turnLeft_);
    yaw_ += yawRate_ * float(step);
    turnLeft_ -= step;
  }
  Out o;
  Quat vehicle = Quat::axisAngle({0, 1, 0}, yaw_);
  o.reported.pose = {vehicle.rotate(clean.position) + offset_, (vehicle * clean.orientation).normalized()};
  o.reported.positionTracked = !drifting;
  if (now < lostUntil_) {
    o.reported.positionValid = o.reported.positionTracked = false;
    o.reported.pose.position = {0, -1.6f, 0};  // whatever the runtime leaves there
  }
  if (now < nanUntil_) {
    float nan = std::nanf("");
    o.reported.pose.position = {nan, nan, nan};
    o.reported.pose.orientation = {nan, nan, nan, nan};
  }
  bool usable = o.reported.positionValid && finite(o.reported.pose);
  if (usable || !haveRender_) {
    lastRender_ = finite(o.reported.pose) ? o.reported.pose : clean;
    haveRender_ = true;
  } else if (finite(o.reported.pose) && o.reported.orientationValid) {
    lastRender_.orientation = o.reported.pose.orientation;  // orientation keeps coming
  } else {
    lastRender_.orientation = (vehicle * clean.orientation).normalized();
  }
  o.render = lastRender_;
  return o;
}

bool TrackingSim::command(const std::vector<std::string>& a, double t) {
  if (a.empty()) return false;
  auto f = [&](size_t i, float d = 0) { return i < a.size() ? std::stof(a[i]) : d; };
  const std::string& k = a[0];
  if (k == "drift") drift({f(1), f(2), f(3)}, f(4, 5), t);
  else if (k == "jump") jump({f(1), f(2), f(3)});
  else if (k == "snap") snap();
  else if (k == "lost") lose(f(1, 2), t);
  else if (k == "nan") nans(f(1, 0.5f), t);
  else if (k == "turn") turn(f(1, 30), f(2, 10), t);
  else if (k == "clear") clear();
  else return false;
  return true;
}

}  // namespace mt
