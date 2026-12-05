#include "scene/tracking.h"

#include <cmath>

namespace mt {

namespace {

bool finiteV(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finiteQ(const Quat& q) {
  return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}
float smoothK(float dt, float tau) { return 1.0f - std::exp(-dt / tau); }

float angleBetween(const Quat& a, const Quat& b) {
  float d = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
  return 2.0f * std::acos(clampf(d, 0, 1));
}

}  // namespace

bool finite(const Pose& p) { return finiteV(p.position) && finiteQ(p.orientation); }

float wrapAngle(float a) {
  if (!std::isfinite(a)) return 0;
  a = std::fmod(a + kPi, 2 * kPi);
  if (a < 0) a += 2 * kPi;
  return a - kPi;
}

float yawOf(Vec3 d) { return std::atan2(-d.x, -d.z); }

void HeadStabilizer::setPlaneMode(bool on) { planeMode_ = on; }

void HeadStabilizer::update(const TrackedPose& raw, float dt) {
  dt = std::isfinite(dt) ? clampf(dt, 0, 0.1f) : 0;

  // Orientation: hold through invalid or non-finite poses, ignore turns no
  // head can make, ease back after a gap.
  Quat q = raw.pose.orientation;
  float qlen = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  bool qOk = raw.orientationValid && finiteQ(q) && std::fabs(qlen - 1) < 0.05f;
  if (qOk) q = q.normalized();
  Vec3 p = raw.pose.position;
  bool pValid = raw.positionValid && finiteV(p) && length(p) < 1e4f;

  if (!started_) {
    if (!qOk) return;  // nothing usable yet
    started_ = true;
    head_.orientation = runtime_.orientation = lastRawQ_ = q;
    head_.position = runtime_.position = pValid ? p : Vec3{};
    lastRaw_ = head_.position;
    haveRaw_ = pValid;
    following_ = true;
    trusted_ = pValid && raw.positionTracked;
    return;
  }

  if (qOk) {
    sinceQ_ += dt;
    float ang = angleBetween(lastRawQ_, q);
    float rate = degrees(ang) / std::max(sinceQ_, 1.0f / 240);
    if (rate > kMaxTurnRate && glitchFor_ < 0.2f) {
      glitchFor_ += dt;  // hold; a real turn this fast does not happen
    } else {
      if (glitchFor_ > 0 || ang > radians(3)) easingQ_ = true;
      glitchFor_ = 0;
      sinceQ_ = 0;
      lastRawQ_ = q;
      runtime_.orientation = q;
    }
    if (glitchFor_ == 0) {
      if (easingQ_) {
        head_.orientation = slerp(head_.orientation, q, smoothK(dt, 0.1f));
        if (angleBetween(head_.orientation, q) < radians(0.3f)) easingQ_ = false;
      } else {
        head_.orientation = q;
      }
    }
  } else {
    sinceQ_ += dt;
  }

  // Position.
  sincePos_ += dt;
  bool jump = false;
  if (pValid && haveRaw_) {
    float allowed = kMaxSpeed * std::max(sincePos_, 1.0f / 240) + 0.005f;
    if (length(p - lastRaw_) > allowed) {
      jump = true;
      ++jumps_;
    }
  }
  bool good = pValid && raw.positionTracked && !jump;
  if (pValid) {
    lastRaw_ = p;
    haveRaw_ = true;
    sincePos_ = 0;
    runtime_.position = p;
  }
  trusted_ = good;
  if (good) {
    goodFor_ += dt;
    badFor_ = 0;
  } else {
    badFor_ += dt;
    goodFor_ = 0;
  }
  if (!planeMode_ && !fallback_ && badFor_ > kFallbackAfter) fallback_ = true;
  if (fallback_ && (planeMode_ || goodFor_ > kFallbackRecover)) fallback_ = false;

  if (bypass_) {
    head_ = runtime_;
    offset_ = {};
    following_ = false;
    return;
  }
  if (orientationOnly()) {
    // Pinned: the head stays at one point, the offset follows the runtime.
    following_ = false;
    if (pValid) offset_ = p - head_.position;
    return;
  }
  if (!good) {
    following_ = false;
    if (pValid) offset_ = p - head_.position;  // hold the head, absorb the change
    return;
  }
  if (!following_) {
    following_ = true;
    offset_ = p - head_.position;
    easeOut_ = length(offset_) < kEaseOutLimit;
  }
  if (easeOut_) {
    float len = length(offset_);
    float move = std::min(len * smoothK(dt, 0.6f), kEaseOutSpeed * dt);
    if (len - move < 1e-4f) {
      offset_ = {};
      easeOut_ = false;
    } else {
      offset_ = offset_ * ((len - move) / len);
    }
  }
  head_.position = p - offset_;
}

void YawFollow::reset() {
  started_ = false;
  rate_ = timer_ = off_ = 0;
  deliberate_ = false;
}

bool YawFollow::update(float headYaw, float screenYaw, float dt) {
  if (!std::isfinite(headYaw) || !std::isfinite(screenYaw) || !(dt > 0)) return false;
  if (!started_) {
    started_ = true;
    lastHead_ = headYaw;
  }
  float inst = std::fabs(wrapAngle(headYaw - lastHead_)) / dt;
  lastHead_ = headYaw;
  rate_ += (inst - rate_) * smoothK(dt, 0.25f);
  off_ = wrapAngle(headYaw - screenYaw);
  if (rate_ > fastRate) deliberate_ = true;
  if (std::fabs(off_) <= zone) {
    deliberate_ = false;
    timer_ = 0;
    return false;
  }
  if (rate_ > steadyRate) {
    timer_ = 0;
    return false;
  }
  timer_ += dt;
  if (timer_ >= (deliberate_ ? dwellAfterLook : dwell)) {
    timer_ = 0;
    deliberate_ = false;
    return true;
  }
  return false;
}

}  // namespace mt
