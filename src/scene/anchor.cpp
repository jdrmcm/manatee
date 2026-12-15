#include "scene/anchor.h"

#include <cmath>

#include "scene/screen.h"

namespace mt {

namespace {

float smoothK(float dt, float tau) { return 1.0f - std::exp(-dt / tau); }

float angleBetween(const Quat& a, const Quat& b) {
  float d = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
  return 2.0f * std::acos(clampf(d, 0, 1));
}

// Eases `p` toward `to`; false once there (then `p` is `to`).
bool chase(Pose& p, const Pose& to, float k) {
  if (length(to.position - p.position) < 1e-4f && angleBetween(p.orientation, to.orientation) < 2e-5f) {
    p = to;
    return false;
  }
  p.position = lerp(p.position, to.position, k);
  p.orientation = slerp(p.orientation, to.orientation, k);
  return true;
}

// One step of a critically damped spring pulling `x` toward `goal`, with
// the exact solution, so a long frame cannot make it overshoot. Works on
// floats and Vec3.
template <class T>
void springStep(T& x, T& vel, const T& goal, float omega, float dt) {
  float ex = std::exp(-omega * dt);
  T e0 = x - goal;
  T b = vel + e0 * omega;
  vel = (vel - b * (omega * dt)) * ex;
  x = goal + (e0 + b * dt) * ex;
}

// Where the head looks, as yaw and pitch, no roll. The yaw is the line of
// sight's own. Only close to straight up or down, where that is undefined,
// does the crown's direction take over, blended in so that a tilted head
// makes no step.
void yawPitchOf(const Pose& p, float& yaw, float& pitch) {
  Vec3 f = p.forward(), up = p.up();
  float s = clampf((std::fabs(f.y) - 0.96f) / 0.035f, 0, 1);
  s = s * s * (3 - 2 * s);
  Vec3 crown = f.y > 0 ? -up : up;
  Vec3 look = normalize(Vec3{f.x, 0, f.z}), steep = normalize(Vec3{crown.x, 0, crown.z});
  Vec3 dir = s <= 0 ? look : s >= 1 ? steep : lerp(look, steep, s);
  yaw = std::atan2(-dir.x, -dir.z);
  pitch = std::asin(clampf(f.y, -1, 1));
}

// Squeezes a lag past `soft` smoothly toward `max`.
float squeeze(float lag, float soft, float max) {
  if (lag <= soft) return lag;
  return soft + (max - soft) * std::tanh((lag - soft) / (max - soft));
}

}  // namespace

const char* placementName(Placement p) {
  switch (p) {
    case Placement::Follow: return "follow";
    case Placement::Lock: return "lock";
    case Placement::Pinned: return "pinned";
  }
  return "follow";
}

Placement placementFromName(const std::string& s) {
  if (s == "lock") return Placement::Lock;
  if (s == "pinned") return Placement::Pinned;
  return Placement::Follow;
}

Placement nextPlacement(Placement current, bool plane) {
  switch (current) {
    case Placement::Follow: return plane ? Placement::Lock : Placement::Pinned;
    case Placement::Lock: return Placement::Pinned;
    case Placement::Pinned: return plane ? Placement::Follow : Placement::Lock;
  }
  return Placement::Lock;
}

// ---------------------------------------------------------------- PinFollow


void PinFollow::pin(const Pose& head, const Pose& anchor) {
  // The follower starts at the view.
  yawPitchOf(head, yaw_, pitch_);
  pitch_ = clampf(pitch_, -kMaxPitch, kMaxPitch);
  pos_ = head.position;
  yawVel_ = pitchVel_ = 0;
  vel_ = {};
  home_ = Pose{pos_, Quat::yawPitch(yaw_, pitch_)}.inverse() * anchor;
  homeShare_ = 1;
  homeVel_ = 0;
  homing_ = false;
  moving_ = false;
  zone_ = 1;
}

void PinFollow::recenter(const Pose&) {
  homing_ = true;
  if (!moving_) ++moves_;
  moving_ = true;
  zone_ = 0;
}

bool PinFollow::update(const Pose& head, Pose& anchor, float dt, bool held) {
  if (!(dt > 0) || !finite(head)) return moving_;
  dt = std::min(dt, 0.1f);
  if (held) {
    held_ = true;
    moving_ = false;
    return false;
  }
  if (held_) {
    // Let go: the screen's new spot is home.
    held_ = false;
    pin(head, anchor);
    return false;
  }

  // Where the follower should be: the view now.
  float hy, hp;
  yawPitchOf(head, hy, hp);
  float goalYaw = yaw_ + wrapAngle(hy - yaw_);
  float goalPitch = clampf(hp, -kMaxPitch, kMaxPitch);
  Vec3 goalPos = head.position;

  // The error: yaw counts less toward the angle the higher the pitch.
  auto angleOff = [&](float ey, float ep, float pitch) { return std::hypot(ey * std::cos(pitch), ep); };
  float ey = goalYaw - yaw_, ep = goalPitch - pitch_;
  Vec3 e = goalPos - pos_;
  float ea = angleOff(ey, ep, pitch_), el = length(e);
  float share = std::max(ea / kZone, el / kPosZone);  // of the zone
  if (!moving_) {
    if (share <= 1) {
      yawOff_ = wrapAngle(ey);
      pitchOff_ = ep;
      posOff_ = std::hypot(e.x, e.z);
      heightOff_ = e.y;
      return false;
    }
    moving_ = true;
    ++moves_;
    zone_ = 1;
  }

  // The zone shrinks away while the view is outside it, and grows back once
  // the follower has caught up.
  if (share > 1)
    zone_ *= std::exp(-dt / kZoneCollapse);
  else if (share < kRegrowShare)
    zone_ = 1 - (1 - zone_) * std::exp(-dt / kZoneRegrow);
  // The spring pulls toward the part of the error past the zone: a goal
  // between the follower and the view, never behind the follower.
  float fa = ea > 1e-9f ? std::max(0.0f, ea - zone_ * kZone) / ea : 0;
  float fl = el > 1e-9f ? std::max(0.0f, el - zone_ * kPosZone) / el : 0;
  springStep(yaw_, yawVel_, yaw_ + ey * fa, kOmega, dt);
  springStep(pitch_, pitchVel_, pitch_ + ep * fa, kOmega, dt);
  springStep(pos_, vel_, pos_ + e * fl, kOmega, dt);
  if (homing_) {
    springStep(homeShare_, homeVel_, 0.0f, kOmega, dt);
    if (homeShare_ < 1e-4f) {
      home_ = {};
      homeShare_ = 1;
      homeVel_ = 0;
      homing_ = false;
    }
  }
  if (!homing_ && (zone_ > 0.98f || share < kRegrowShare) && std::hypot(yawVel_ * std::cos(pitch_), pitchVel_) < kSettleTurn &&
      length(vel_) < kSettleSpeed) {
    // At rest again until the view leaves the zone.
    zone_ = 1;
    yawVel_ = pitchVel_ = 0;
    vel_ = {};
    moving_ = false;
  }

  // What is shown trails the view by no more than the cap. The spring's own
  // state may trail further on a fast turn, up to twice the cap.
  ey = goalYaw - yaw_;
  ep = goalPitch - pitch_;
  e = goalPos - pos_;
  ea = angleOff(ey, ep, pitch_);
  el = length(e);
  if (ea > 2 * kMaxLag) {
    float k = 1 - 2 * kMaxLag / ea;
    yaw_ += ey * k;
    pitch_ += ep * k;
    ey -= ey * k;
    ep -= ep * k;
    ea = 2 * kMaxLag;
  }
  if (el > 2 * kMaxLagPos) {
    pos_ = pos_ + e * (1 - 2 * kMaxLagPos / el);
    e = goalPos - pos_;
    el = 2 * kMaxLagPos;
  }
  float ka = ea > 1e-9f ? squeeze(ea, kSoftLag, kMaxLag) / ea : 1;
  float kl = el > 1e-9f ? squeeze(el, kSoftLagPos, kMaxLagPos) / el : 1;
  float showYaw = goalYaw - ey * ka, showPitch = goalPitch - ep * ka;
  Vec3 showPos = goalPos - e * kl;
  yawOff_ = wrapAngle(ey * ka);
  pitchOff_ = ep * ka;
  posOff_ = std::hypot(e.x * kl, e.z * kl);
  heightOff_ = e.y * kl;
  Pose home = home_;
  if (homing_) home = {home_.position * homeShare_, slerp(Quat{}, home_.orientation, homeShare_)};
  anchor = Pose{showPos, Quat::yawPitch(wrapAngle(showYaw), showPitch)} * home;
  return true;
}

// ---------------------------------------------------------------- ScreenAnchor

void ScreenAnchor::start(const Pose& head) {
  anchor_ = target_ = room_ = anchorFromHead(head);
  valid_ = true;
}

bool ScreenAnchor::update(const Pose& head, float dt, bool followAllowed, bool held) {
  if (!valid_) start(head);
  bool moving = false;

  if (mode_ == Placement::Pinned) return pin_.update(head, anchor_, dt, held);

  // Plane mode: bring the screen back after the vehicle turns.
  if (mode_ == Placement::Follow && followAllowed && std::fabs(head.forward().y) < 0.8f &&
      follow_.update(yawOf(head.forward()), yawOf(target_.forward()), dt)) {
    // An eased glide (slow start, slow end) rather than a chase.
    glideFrom_ = anchor_;
    target_ = anchorFromHead(head);
    glideT_ = 0;
    ++follows_;
  }

  if (glideT_ >= 0) {
    glideT_ = std::min(1.0f, glideT_ + dt / kGlide);
    float e = glideT_ * glideT_ * (3 - 2 * glideT_);  // smoothstep: gentle start and end
    anchor_.position = lerp(glideFrom_.position, target_.position, e);
    anchor_.orientation = slerp(glideFrom_.orientation, target_.orientation, e);
    moving = true;
    if (glideT_ >= 1) glideT_ = -1;
  } else if (chase(anchor_, target_, smoothK(dt, tau_))) {
    moving = true;
  } else {
    tau_ = 0.12f;
  }

  // The room stays level: the anchor's position and yaw.
  Pose level = anchorFromHead(anchor_);
  if (roomEase_) {
    roomEase_ = chase(room_, level, smoothK(dt, 0.3f));
    moving |= roomEase_;
  } else {
    room_ = level;
  }
  return moving;
}

void ScreenAnchor::setMode(Placement m, const Pose& head) {
  if (!valid_) start(head);
  if (m == mode_) return;
  follow_.reset();
  glideT_ = -1;
  if (m == Placement::Pinned) {
    // The screen stays where it is; from now on it keeps this spot in
    // view.
    pin_.pin(head, anchor_);
    target_ = anchor_;
  } else if (mode_ == Placement::Pinned) {
    // World-placed where it is now, which is in view, and level again.
    anchor_ = target_ = anchorFromHead(anchor_);
    roomEase_ = true;
  }
  mode_ = m;
}

void ScreenAnchor::restore(const ScreenAnchor& earlier) {
  Pose anchor = anchor_, room = room_;
  *this = earlier;
  room_ = room;
  roomEase_ = true;
  if (mode_ != Placement::Pinned) {
    anchor_ = anchor;
    glideT_ = -1;
    tau_ = 0.12f;
  }
}

void ScreenAnchor::recenter(const Pose& head, bool roomOnly) {
  if (!valid_) start(head);
  if (mode_ == Placement::Pinned) {
    if (roomOnly)
      room_ = anchorFromHead(head);
    else
      pin_.recenter(head);
    return;
  }
  target_ = anchorFromHead(head);
  tau_ = 0.12f;
  glideT_ = -1;
  follow_.reset();
}

}  // namespace mt
