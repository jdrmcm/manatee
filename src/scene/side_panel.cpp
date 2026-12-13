#include "scene/side_panel.h"

#include <algorithm>
#include <cmath>

namespace mt {

namespace {

float angleFrom(Vec3 viewer, Vec3 a, Vec3 b) {
  Vec3 da = normalize(a - viewer), db = normalize(b - viewer);
  return degrees(std::acos(clampf(dot(da, db), -1, 1)));
}

// A point and its normal on the screen at arc length `x`, height `y`, in
// the screen's own space.
void surfaceAt(const ScreenGeometry& g, float x, float y, Vec3& p, Vec3& n) {
  if (g.flat()) {
    p = {x, y, 0};
    n = {0, 0, 1};
    return;
  }
  float th = x / g.radius;
  p = {g.radius * std::sin(th), y, g.radius - g.radius * std::cos(th)};
  n = {-std::sin(th), 0, std::cos(th)};
}

// Turn about the screen's up axis that points +Z from `p` toward `v`.
float yawToward(Vec3 p, Vec3 v) { return std::atan2(v.x - p.x, v.z - p.z); }

}  // namespace

SidePanelFit fitSidePanel(const ScreenGeometry& g, Vec3 viewer, Vec2 px, float mpp, bool wasOver, float overBottom) {
  Vec3 v = g.pose.inverseTransform(viewer);  // the viewer in the screen's space

  // Beside: hinged at its left edge, a small gap right of the screen's
  // edge (along the surface's tangent there), turned toward the viewer,
  // as tall as the screen within the scale limits.
  Vec3 edge, n;
  surfaceAt(g, g.width * 0.5f, 0, edge, n);
  Vec3 tangent{n.z, 0, -n.x};
  Vec3 hinge = edge + tangent * (kSideGapPx * mpp);
  auto beside = [&](float scale) {
    SidePanelFit b;
    float w = px.x * mpp * scale;
    Vec3 c = hinge + tangent * (w * 0.5f);
    float yaw = 0;
    for (int i = 0; i < 3; ++i) {
      yaw = yawToward(c, v);
      c = hinge + Vec3{std::cos(yaw), 0, -std::sin(yaw)} * (w * 0.5f);
    }
    b.pose = g.pose * Pose{c, Quat::axisAngle({0, 1, 0}, yaw)};
    b.width = w;
    b.height = px.y * mpp * scale;
    b.metersPerPx = mpp * scale;
    b.besideAngle = angleFrom(viewer, g.pose.position, b.pose.position);
    return b;
  };
  float limit = wasOver ? kSideBesideReturn : kSideBesideLimit;
  float s = clampf(g.height / (px.y * mpp), kSideMinScale, kSideMaxScale);
  SidePanelFit f = beside(s);
  if (f.besideAngle > limit) {
    // Too far out at that size: smaller, down to the least readable size.
    SidePanelFit least = beside(kSideMinScale);
    if (least.besideAngle <= limit) {
      float lo = kSideMinScale, hi = s;
      for (int i = 0; i < 16; ++i) {
        float mid = (lo + hi) * 0.5f;
        (beside(mid).besideAngle > limit ? hi : lo) = mid;
      }
      f = beside(lo);
    } else {
      f.over = true;
    }
  }
  if (!f.over) return f;

  // Over: the right part of the screen, level with its center where it
  // fits (a screen this large reaches far up and down), above the
  // controls, no taller than the room there and no larger than the
  // standard density.
  float margin = kSideOverMarginPx * mpp;
  float top = g.height * 0.5f - margin;
  float bottom = std::max(-g.height * 0.5f + margin, overBottom);
  s = clampf((top - bottom) / (px.y * mpp), 0.6f, 1.0f);
  float w = px.x * mpp * s, h = px.y * mpp * s;
  float y = std::min(std::max(0.f, bottom + h * 0.5f), top - h * 0.5f);
  // Turned toward the viewer and lifted clear of the surface: the turned
  // panel's near edge, and a curved screen bending forward under its ends.
  auto overPose = [&](float x) {
    Vec3 p;
    surfaceAt(g, x, y, p, n);
    float yaw = yawToward(p, v);
    float turn = yaw - std::atan2(n.x, n.z);
    float lift = w * 0.5f * std::fabs(std::sin(turn)) + 0.008f * length(v - p);
    if (!g.flat()) lift += w * w / (8 * g.radius);
    return g.pose * Pose{p + n * lift, Quat::axisAngle({0, 1, 0}, yaw)};
  };
  auto angleAt = [&](float x) { return angleFrom(viewer, g.pose.position, overPose(x).position); };
  float x = std::max(0.f, g.width * 0.5f - margin - w * 0.5f);
  if (angleAt(x) > kSideOverMaxAngle) {
    float lo = 0, hi = x;
    for (int i = 0; i < 24; ++i) {
      float mid = (lo + hi) * 0.5f;
      (angleAt(mid) > kSideOverMaxAngle ? hi : lo) = mid;
    }
    x = lo;
  }
  f.pose = overPose(x);
  f.width = w;
  f.height = h;
  f.metersPerPx = mpp * s;
  return f;
}

float underCornerEdge(float screenWidth, float boxWidth, float clearHalf) {
  return std::max(screenWidth * 0.5f, clearHalf + boxWidth);
}

}  // namespace mt
