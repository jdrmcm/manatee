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

// Rotation as axis times angle (radians), the short way round.
Vec3 rotationVector(Quat q) {
  q = q.normalized();
  if (q.w < 0) q = {-q.x, -q.y, -q.z, -q.w};
  Vec3 v{q.x, q.y, q.z};
  float s = length(v);
  if (s < 1e-7f) return v * 2.0f;
  return v * (2.0f * std::atan2(s, q.w) / s);
}

Quat fromRotationVector(Vec3 v) {
  float a = length(v);
  if (a < 1e-7f) return Quat{v.x * 0.5f, v.y * 0.5f, v.z * 0.5f, 1}.normalized();
  return Quat::axisAngle(v, a);
}

// One step of a critically damped spring pulling `p` toward `goal`, with
// the exact solution so a long frame cannot make it overshoot. `vel` is
// in m/s, `spin` a rotation vector in rad/s.
void springStep(Pose& p, Vec3& vel, Vec3& spin, const Pose& goal, float omega, float dt) {
  float ex = std::exp(-omega * dt);
  auto step = [&](Vec3 e0, Vec3& v) {
    Vec3 b = v + e0 * omega;
    v = (v - b * (omega * dt)) * ex;
    return (e0 + b * dt) * ex;
  };
  p.position = goal.position + step(p.position - goal.position, vel);
  Vec3 e = step(rotationVector(p.orientation * goal.orientation.conjugate()), spin);
  p.orientation = (fromRotationVector(e) * goal.orientation).normalized();
}

// The shortest rotation taking direction `a` onto `b` (both unit length).
Quat fromTo(Vec3 a, Vec3 b) {
  Vec3 axis = cross(a, b);
  float s = length(axis), c = dot(a, b);
  if (s < 1e-6f) return {};  // the same way (or exactly opposite: leave it)
  return Quat::axisAngle(axis, std::atan2(s, c));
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

// ---------------------------------------------------------------- HeadPin

void HeadPin::pin(const Pose& head, const Pose& anchor) {
  rel_ = head.inverse() * anchor;
  gliding_ = glideNow_ = false;
  vel_ = spin_ = {};
  over_ = 0;
}

void HeadPin::moveTo(const Pose& head, const Pose& target) {
  rel_ = head.inverse() * target;
  glideNow_ = true;
}

void HeadPin::measure(const Pose& head, const Pose& anchor, Vec3 screen) {
  Pose cur = head.inverse() * anchor;
  Vec3 c = length(screen) > 0.05f ? screen : Vec3{0, 0, -1};
  // The screen's center seen from the eye, now and at the pinned spot.
  Vec3 pc = cur.transform(c), pp = rel_.transform(c);
  auto yaw = [](Vec3 p) { return std::atan2(p.x, -p.z); };
  auto pitch = [](Vec3 p) { return std::atan2(p.y, std::hypot(p.x, p.z)); };
  yawOff_ = wrapAngle(yaw(pc) - yaw(pp));
  pitchOff_ = pitch(pc) - pitch(pp);
  // Roll about the line of sight: turn the current direction onto the
  // pinned one, then compare a sideways axis of the anchor.
  Vec3 dc = normalize(pc), dp = normalize(pp);
  Vec3 rc = fromTo(dc, dp).rotate(cur.orientation.rotate({1, 0, 0}));
  Vec3 rp = rel_.orientation.rotate({1, 0, 0});
  rc = rc - dp * dot(rc, dp);
  rp = rp - dp * dot(rp, dp);
  rollOff_ = length(rc) > 0.1f && length(rp) > 0.1f ? std::atan2(dot(cross(rp, rc), dp), dot(rp, rc)) : 0;
  posOff_ = length(anchor.position - (head * rel_).position);
}

void HeadPin::startGlide(const Pose& anchor) {
  gliding_ = true;
  glideNow_ = false;
  lead_ = anchor;
  vel_ = spin_ = leadVel_ = leadSpin_ = {};
  over_ = 0;
  ++glides_;
}

bool HeadPin::update(const Pose& head, Pose& anchor, Vec3 screen, float dt, bool held) {
  if (!(dt > 0) || !finite(head)) return gliding_;
  dt = std::min(dt, 0.1f);
  if (held) {
    held_ = true;
    gliding_ = false;
    vel_ = spin_ = {};
    over_ = 0;
    return false;
  }
  if (held_) {
    // Let go: the screen's new spot is the pinned one.
    held_ = false;
    pin(head, anchor);
    return false;
  }

  Pose target = head * rel_;
  measure(head, anchor, screen);
  if (!gliding_) {
    bool out = std::fabs(yawOff_) > kYawLimit || std::fabs(pitchOff_) > kPitchLimit ||
               std::fabs(rollOff_) > kRollLimit || posOff_ > kPosLimit;
    over_ = out ? over_ + dt : 0;
    // Still counting: keep frames coming so the dwell can end.
    if (!glideNow_ && over_ < kDwell) return over_ > 0;
    startGlide(anchor);
  }

  // The lead follows the pinned spot, and the anchor follows the lead.
  springStep(lead_, leadVel_, leadSpin_, target, kOmega, dt);
  springStep(anchor, vel_, spin_, lead_, kOmega, dt);

  if (length(anchor.position - target.position) < kSettlePos &&
      angleBetween(anchor.orientation, target.orientation) < kSettleAngle && length(vel_) < kSettleSpeed &&
      length(spin_) < kSettleTurn) {
    // There: world-fixed again until the next time it is too far off.
    gliding_ = false;
    vel_ = spin_ = leadVel_ = leadSpin_ = {};
  }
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

  if (mode_ == Placement::Pinned) return pin_.update(head, anchor_, screen_, dt, held);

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
    // view, lazily.
    pin_.pin(head, anchor_);
    target_ = anchor_;
  } else if (mode_ == Placement::Pinned) {
    // World-placed where it is now, which is in view.
    target_ = anchor_;
    roomEase_ = true;
  }
  mode_ = m;
}

void ScreenAnchor::recenter(const Pose& head, Placement unpinTo, bool keepPinned) {
  if (!valid_) start(head);
  if (mode_ == Placement::Pinned && keepPinned) {
    room_ = anchorFromHead(head);
    return;
  }
  if (mode_ == Placement::Pinned) {
    mode_ = unpinTo == Placement::Pinned ? Placement::Follow : unpinTo;
    roomEase_ = true;
  }
  target_ = anchorFromHead(head);
  tau_ = 0.12f;
  glideT_ = -1;
  follow_.reset();
}

void ScreenAnchor::repin(const Pose& head) {
  if (mode_ != Placement::Pinned) return;
  pin_.moveTo(head, anchorFromHead(head));
}

}  // namespace mt
