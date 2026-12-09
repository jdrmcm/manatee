// How much of the app shows while the XR session gains and loses input
// focus. The Steam button (the system menu, the system passthrough) takes
// focus away and leaves the session visible; the app's screen and menus
// would still show there but not work, so everything fades out and comes
// back when focus returns. A short loss does not start the fade, so the
// picture does not flicker.
#pragma once

#include <algorithm>

namespace mt {

class FocusFade {
 public:
  static constexpr float kSeconds = 0.25f;  // a full fade, out or in
  static constexpr float kHold = 0.1f;      // focus gone this long before the fade starts

  explicit FocusFade(bool shown = true) : progress_(shown ? 1.f : 0.f) {}

  // Returns true while the value changes.
  bool step(bool focused, float dt) {
    float was = progress_;
    if (focused) {
      lost_ = 0;
      progress_ = std::min(1.f, progress_ + dt / kSeconds);
    } else {
      lost_ += dt;
      if (lost_ >= kHold) progress_ = std::max(0.f, progress_ - dt / kSeconds);
    }
    return progress_ != was;
  }
  // 0 nothing shows, 1 everything does; eased at both ends.
  float value() const { return progress_ * progress_ * (3.f - 2.f * progress_); }
  bool gone() const { return progress_ <= 0.f; }
  bool full() const { return progress_ >= 1.f; }

 private:
  float progress_;
  float lost_ = 0;
};

}  // namespace mt
