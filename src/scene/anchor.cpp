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

Vec3 rotateY(float yaw, Vec3 v) { return Quat::axisAngle({0, 1, 0}, yaw).rotate(v); }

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
  Pose level = anchorFromHead(head);
  float hy = yawOf(level.forward());
  float ay = yawOf(anchor.forward());
  homeYaw_ = wrapAngle(ay - hy);
  homePos_ = rotateY(-hy, anchor.position - head.position);
  startFrom(anchor);
  moving_ = now_ = false;
  rest_ = 0;
}

void PinFollow::recenter(const Pose& head) {
  homeYaw_ = 0;
  homePos_ = {};
  now_ = true;
}

void PinFollow::startFrom(const Pose& anchor) {
  yaw_ = leadYaw_ = yawOf(anchor.forward());
  pos_ = leadPos_ = anchor.position;
  yawVel_ = leadYawVel_ = 0;
  vel_ = leadVel_ = {};
}

bool PinFollow::update(const Pose& head, Pose& anchor, float dt, bool held) {
  if (!(dt > 0) || !finite(head)) return moving_;
  dt = std::min(dt, 0.1f);
  // The head's facing as a level pose (anchorFromHead copes with looking
  // straight up or down), and how fast it turns and moves.
  float hy = yawOf(anchorFromHead(head).forward());
  Vec3 hp = head.position;
  if (!seen_) {
    seen_ = true;
    headYaw_ = hy;
    headPos_ = hp;
  }
  float k = 1.0f - std::exp(-dt / 0.1f);
  turnRate_ += (std::fabs(wrapAngle(hy - headYaw_)) / dt - turnRate_) * k;
  moveRate_ += (length(hp - headPos_) / dt - moveRate_) * k;
  headYaw_ = hy;
  headPos_ = hp;

  if (held) {
    held_ = true;
    moving_ = now_ = false;
    rest_ = 0;
    return false;
  }
  if (held_) {
    // Let go: the screen's new spot is home.
    held_ = false;
    pin(head, anchor);
    return false;
  }
  if (!moving_) startFrom(anchor);  // the caller's anchor is the truth at rest

  // Home as seen from the head now.
  float goalYaw = hy + homeYaw_;
  Vec3 goalPos = hp + rotateY(hy, homePos_);
  // Measured from where the anchor is, or during a move from its target.
  float refYaw = moving_ ? targetYaw_ : yaw_;
  Vec3 refPos = moving_ ? targetPos_ : pos_;
  Vec3 d = goalPos - refPos;
  yawOff_ = wrapAngle(goalYaw - refYaw);
  posOff_ = std::hypot(d.x, d.z);
  heightOff_ = d.y;
  float zone = moving_ ? kRetargetZone : kZone;
  float posZone = moving_ ? kPosZone * 0.5f : kPosZone, heightZone = moving_ ? kHeightZone * 0.5f : kHeightZone;
  bool out = std::fabs(yawOff_) > zone || posOff_ > posZone || std::fabs(heightOff_) > heightZone;
  bool resting = turnRate_ < kRestTurn && moveRate_ < kRestMove;
  rest_ = out && resting ? rest_ + dt : 0;
  if (rest_ >= kDwell || now_) {
    // A new target: home as seen from the head now. The springs keep
    // their state, so a move under way bends toward it smoothly.
    targetYaw_ = yaw_ + wrapAngle(goalYaw - yaw_);
    if (moving_) leadYaw_ = yaw_ + wrapAngle(leadYaw_ - yaw_);
    targetPos_ = goalPos;
    if (!moving_) {
      moving_ = true;
      ++moves_;
    }
    rest_ = 0;
    now_ = false;
  }
  if (!moving_) return rest_ > 0;  // still counting: keep frames coming

  // The lead follows the target, and the anchor follows the lead.
  springStep(leadYaw_, leadYawVel_, targetYaw_, kOmega, dt);
  springStep(leadPos_, leadVel_, targetPos_, kOmega, dt);
  springStep(yaw_, yawVel_, leadYaw_, kOmega, dt);
  springStep(pos_, vel_, leadPos_, kOmega, dt);
  if (std::fabs(yaw_ - targetYaw_) < kSettleAngle && std::fabs(leadYaw_ - targetYaw_) < kSettleAngle &&
      std::fabs(yawVel_) < kSettleTurn && std::fabs(leadYawVel_) < kSettleTurn &&
      length(pos_ - targetPos_) < kSettlePos && length(leadPos_ - targetPos_) < kSettlePos &&
      length(vel_) < kSettleSpeed && length(leadVel_) < kSettleSpeed) {
    // There: world-fixed again until the head settles away from home.
    yaw_ = targetYaw_;
    pos_ = targetPos_;
    moving_ = false;
  }
  anchor = Pose{pos_, Quat::axisAngle({0, 1, 0}, wrapAngle(yaw_))};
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
