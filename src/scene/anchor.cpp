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

bool same(const Pose& a, const Pose& b) {
  return length(a.position - b.position) < 1e-5f && angleBetween(a.orientation, b.orientation) < 1e-5f;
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

void HeadPin::pin(const Pose& head, const Pose& target, bool ease) {
  relTarget_ = head.inverse() * target;
  if (!ease) {
    rel_ = relTarget_;
    head_ = head;
    lastRaw_ = head.orientation;
    rate_ = 0;
  }
}

Pose HeadPin::update(const Pose& head, float dt) {
  if (dt > 0 && finite(head)) {
    // How fast the head turns, smoothed a little so one noisy frame does
    // not open the filter.
    float inst = angleBetween(lastRaw_, head.orientation) / dt;
    lastRaw_ = head.orientation;
    rate_ += (inst - rate_) * smoothK(dt, 0.03f);
    float t = clampf((rate_ - kSlowRate) / (kFastRate - kSlowRate), 0, 1);
    float k = smoothK(dt, lerpf(kTauSteady, kTauMoving, t));
    head_.position = lerp(head_.position, head.position, k);
    head_.orientation = slerp(head_.orientation, head.orientation, k);
    chase(rel_, relTarget_, smoothK(dt, 0.12f));
  }
  return head_ * rel_;
}

// ---------------------------------------------------------------- ScreenAnchor

void ScreenAnchor::start(const Pose& head) {
  anchor_ = target_ = room_ = anchorFromHead(head);
  valid_ = true;
}

bool ScreenAnchor::update(const Pose& head, float dt, bool followAllowed) {
  if (!valid_) start(head);
  bool moving = false;

  if (mode_ == Placement::Pinned) {
    Pose next = pin_.update(head, dt);
    moving = !same(next, anchor_);
    anchor_ = next;
    return moving;
  }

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
    // The screen stays where it is; from now on it keeps this offset from
    // the head.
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
  pin_.pin(head, anchorFromHead(head), true);
}

}  // namespace mt
