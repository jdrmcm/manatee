// Animation helpers. `Smoothed` chases a target with exponential decay, which
// handles retargeting mid-flight without jumps. `Tween` runs a fixed-length
// eased transition. Both report whether they still move, so the app only
// redraws while something changes.
#pragma once

#include <cmath>

#include "core/math.h"

namespace mt::ui {

namespace ease {
inline float outCubic(float t) { t = 1 - t; return 1 - t * t * t; }
inline float inOutCubic(float t) { return t < 0.5f ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3.0f) / 2; }
inline float outBack(float t) { const float c1 = 1.4f, c3 = c1 + 1; float u = t - 1; return 1 + c3 * u * u * u + c1 * u * u; }
}  // namespace ease

struct Smoothed {
  float value = 0, target = 0;
  float tau = 0.09f;  // seconds to cover ~63% of the gap

  Smoothed() = default;
  Smoothed(float v, float t = 0.09f) : value(v), target(v), tau(t) {}
  void set(float t) { target = t; }
  void snap(float v) { value = target = v; }
  // Returns true while still moving.
  bool step(float dt) {
    if (value == target) return false;
    float k = 1.0f - std::exp(-dt / tau);
    value += (target - value) * k;
    if (std::fabs(target - value) < 0.0015f) value = target;
    return true;
  }
  operator float() const { return value; }
};

// Finger scrolling for a scroll position held in a Smoothed: a drag moves it
// one to one, with a soft give past the ends; on release it coasts and
// slows down, and anything past an end eases back inside.
struct DragScroll {
  static constexpr float kGive = 140;      // px at most past an end while dragging
  static constexpr float kFriction = 0.33f;  // seconds for the coasting speed to fall to 37%
  bool dragging = false;
  float velocity = 0;  // px/s while coasting
  float raw = 0;       // the drag position without the give

  void begin(Smoothed& s) {
    dragging = true;
    velocity = 0;
    raw = s.value;
    s.snap(s.value);
  }
  void drag(Smoothed& s, float delta, float maxScroll) {
    raw += delta;
    s.snap(withGive(raw, maxScroll));
  }
  void release(Smoothed& s, float v, float maxScroll) {
    dragging = false;
    if (s.value < 0 || s.value > maxScroll) {
      velocity = 0;
      s.set(clampf(s.value, 0, maxScroll));
      return;
    }
    velocity = clampf(v, -7000, 7000);
    if (std::fabs(velocity) < 60) velocity = 0;
  }
  void stop() { velocity = 0; }
  // Coasting; true while it moves the position.
  bool step(Smoothed& s, float dt, float maxScroll) {
    if (dragging || velocity == 0) return false;
    float t = s.target + velocity * dt;
    velocity *= std::exp(-dt / kFriction);
    if (std::fabs(velocity) < 25) velocity = 0;
    if (t < 0 || t > maxScroll) {
      // Run a little past the end, then ease back.
      s.snap(t < 0 ? std::max(t, -kGive * 0.3f) : std::min(t, maxScroll + kGive * 0.3f));
      s.set(clampf(t, 0, maxScroll));
      velocity = 0;
      return true;
    }
    s.snap(t);
    return true;
  }
  static float withGive(float x, float maxScroll) {
    auto give = [](float over) { return kGive * (1 - std::exp(-over / kGive)); };
    if (x < 0) return -give(-x);
    if (x > maxScroll) return maxScroll + give(x - maxScroll);
    return x;
  }
};

struct Tween {
  float from = 0, to = 0, duration = 0.2f, elapsed = 0;
  float (*curve)(float) = ease::outCubic;

  void start(float f, float t, float d) { from = f; to = t; duration = d; elapsed = 0; }
  bool step(float dt) {
    if (elapsed >= duration) return false;
    elapsed = std::min(duration, elapsed + dt);
    return true;
  }
  bool running() const { return elapsed < duration; }
  float value() const {
    float t = duration > 0 ? clampf(elapsed / duration, 0, 1) : 1;
    return lerpf(from, to, curve(t));
  }
};

}  // namespace mt::ui
