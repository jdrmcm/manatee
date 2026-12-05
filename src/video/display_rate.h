// Picks the headset refresh rate for what is on screen. Video looks best at
// a whole multiple of its frame rate (24 fps at 72, 96 or 120 Hz), and a
// lower rate costs less battery; the browser wants smooth motion.
#pragma once

#include <cmath>
#include <vector>

namespace mt {

// `fps` 0 means no video. Returns 0 when nothing is offered.
inline float chooseRefreshRate(const std::vector<float>& rates, double fps) {
  float best = 0;
  if (fps > 1) {
    // Lowest whole multiple at 72 Hz or more.
    for (float r : rates) {
      double k = r / fps;
      if (r >= 71.5f && std::fabs(k - std::round(k)) < 0.01 && (best == 0 || r < best)) best = r;
    }
    if (best > 0) return best;
  }
  // Otherwise 90 Hz, or the nearest offered.
  for (float r : rates)
    if (best == 0 || std::fabs(r - 90) < std::fabs(best - 90)) best = r;
  return best;
}

}  // namespace mt
