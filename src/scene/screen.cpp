#include "scene/screen.h"

#include <cmath>

#include "scene/tracking.h"

namespace mt {

void ScreenPlacement::face() { orientation = faceViewer(center - viewer, roll); }

void ScreenPlacement::clampSize() { width = ScreenManipulator::clampWidth(width, length(center - viewer)); }

float ScreenManipulator::minWidthAt(float distance) {
  return std::max(kMinWidth, 2 * distance * std::tan(kMinAngle * 0.5f));
}

float ScreenManipulator::maxWidthAt(float distance) {
  return std::max(minWidthAt(distance), std::min(kMaxWidth, 2 * distance * std::tan(kMaxAngle * 0.5f)));
}

float ScreenManipulator::clampWidth(float width, float distance) {
  if (!std::isfinite(width)) width = ScreenPlacement{}.width;
  return clampf(width, minWidthAt(distance), maxWidthAt(distance));
}

void ScreenPlacement::save(Config& c) const {
  c.setFloat("screen.x", center.x);
  c.setFloat("screen.y", center.y);
  c.setFloat("screen.z", center.z);
  c.setFloat("screen.width", width);
  c.setBool("screen.curved", curved);
  c.setFloat("screen.roll", roll);
}

void ScreenPlacement::load(Config& c) {
  for (const char* k : {"screen.qx", "screen.qy", "screen.qz", "screen.qw"}) c.remove(k);
  if (!c.has("screen.width")) return;
  center = {c.getFloat("screen.x", center.x), c.getFloat("screen.y", center.y), c.getFloat("screen.z", center.z)};
  width = clampf(c.getFloat("screen.width", width), ScreenManipulator::kMinWidth, ScreenManipulator::kMaxWidth);
  curved = c.getBool("screen.curved", curved);
  float r = c.getFloat("screen.roll", 0);
  roll = std::isfinite(r) ? snapRoll(r) : 0;
  float d = length(center);
  if (!(d > ScreenManipulator::kMinDistance * 0.9f) || !(d < ScreenManipulator::kMaxDistance * 1.1f)) *this = {};
  viewer = {};
  face();
  clampSize();
}

float snapRoll(float raw) {
  float r = wrapAngle(raw);
  if (std::fabs(r) < kRollZero) return 0;
  return wrapAngle(std::round(r / kRollStep) * kRollStep);
}

Pose anchorFromHead(const Pose& head) {
  Vec3 f = head.forward();
  Vec3 dir{f.x, 0, f.z};
  if (std::fabs(f.y) > 0.8f) {
    Vec3 up = head.up();
    // Looking up: forward is away from the crown. Looking down: toward it.
    dir = f.y > 0 ? Vec3{-up.x, 0, -up.z} : Vec3{up.x, 0, up.z};
  }
  if (length(dir) < 1e-4f) dir = {0, 0, -1};
  float yaw = std::atan2(-dir.x, -dir.z);
  return {head.position, Quat::axisAngle({0, 1, 0}, yaw)};
}

Quat faceViewer(Vec3 center, float roll) {
  // Yaw and pitch from the center alone: nothing of an earlier
  // orientation carries over. Straight overhead or underfoot the yaw is
  // undefined; 0 keeps the screen's top away from the viewer.
  float h = std::hypot(center.x, center.z);
  float yaw = h > 1e-4f ? std::atan2(-center.x, -center.z) : 0;
  float pitch = std::atan2(center.y, h);
  return (Quat::yawPitch(yaw, pitch) * Quat::axisAngle({0, 0, 1}, roll)).normalized();
}

bool easeShown(ScreenPlacement& s, const ScreenPlacement& t, float k, bool followViewer) {
  Vec3 dc = t.center - s.center;
  Vec3 dv = t.viewer - s.viewer;
  float dw = t.width - s.width;
  float dr = wrapAngle(t.roll - s.roll);
  bool moving = length(dc) > 1e-4f || length(dv) > 1e-4f || std::fabs(dw) > 1e-4f || std::fabs(dr) > 1e-4f;
  if (moving) {
    s.center = s.center + dc * k;
    s.viewer = followViewer ? t.viewer : s.viewer + dv * k;
    s.width += dw * k;
    s.roll = wrapAngle(s.roll + dr * k);
  } else {
    s.center = t.center;
    s.viewer = t.viewer;
    s.width = t.width;
    s.roll = t.roll;
  }
  // Easing the orientation apart from the center would turn the screen a
  // little away from the viewer while it caught up.
  s.face();
  s.curved = t.curved;
  return moving;
}

ScreenGeometry ScreenGeometry::make(const ScreenPlacement& p, const Pose& anchor, float aspect, float curveAmount) {
  ScreenGeometry g;
  g.pose = anchor * Pose{p.center, p.orientation};
  // A pitched anchor (pinned, looking up or down) turns a screen that sits
  // off to one side about its line of sight. Rebuild the facing from yaw and
  // pitch so the screen stays level, then put back its own roll. Straight
  // up or down the yaw is undefined, so the pose stays as it is.
  Vec3 d = g.pose.orientation.rotate({0, 0, -1});
  if (std::fabs(d.y) < 0.999f) {
    float yaw = std::atan2(-d.x, -d.z), pitch = std::asin(clampf(d.y, -1, 1));
    g.pose.orientation = (Quat::yawPitch(yaw, pitch) * Quat::axisAngle({0, 0, 1}, p.roll)).normalized();
  }
  g.width = p.width;
  g.height = p.width / std::max(aspect, 0.1f);
  if (aspect < 1) {
    // A portrait picture (a phone held upright): the screen keeps the
    // height a 16:9 screen of this width would have and narrows, instead
    // of growing taller than the room.
    g.height = p.width * (9.f / 16.f);
    g.width = g.height * std::max(aspect, 0.1f);
  }
  g.curve = clampf(curveAmount, 0, 1);
  if (!g.flat()) {
    float base = std::max(length(p.center), 1.0f);
    float minRadius = g.width / 2.6f;  // keep the arc under ~150 degrees
    g.radius = std::max(base, minRadius) / g.curve;
  }
  return g;
}

Vec3 ScreenGeometry::point(float x, float y) const {
  if (flat()) return pose.transform({x, y, 0});
  float th = x / radius;
  return pose.transform({radius * std::sin(th), y, radius - radius * std::cos(th)});
}

Vec3 ScreenGeometry::normal(float x) const {
  if (flat()) return pose.orientation.rotate({0, 0, 1});
  float th = x / radius;
  return pose.orientation.rotate({-std::sin(th), 0, std::cos(th)});
}

std::optional<SurfaceHit> ScreenGeometry::hit(const Ray& ray, float margin) const {
  Vec3 o = pose.inverseTransform(ray.origin);
  Vec3 d = pose.orientation.conjugate().rotate(ray.dir);
  float t;
  Vec2 local;
  if (flat()) {
    if (d.z >= -1e-6f) return std::nullopt;  // parallel or from behind
    t = -o.z / d.z;
    if (t <= 0) return std::nullopt;
    local = {o.x + d.x * t, o.y + d.y * t};
  } else {
    float R = radius;
    float a = d.x * d.x + d.z * d.z;
    if (a < 1e-9f) return std::nullopt;
    float b = 2 * (o.x * d.x + (o.z - R) * d.z);
    float c = o.x * o.x + (o.z - R) * (o.z - R) - R * R;
    float disc = b * b - 4 * a * c;
    if (disc < 0) return std::nullopt;
    float sq = std::sqrt(disc);
    float roots[2] = {(-b - sq) / (2 * a), (-b + sq) / (2 * a)};
    t = -1;
    for (float r : roots) {
      if (r <= 0) continue;
      float hz = o.z + d.z * r;
      if (hz < R) { t = r; break; }  // the half of the cylinder holding the screen
    }
    if (t < 0) return std::nullopt;
    float hx = o.x + d.x * t, hz = o.z + d.z * t;
    local = {R * std::atan2(hx, R - hz), o.y + d.y * t};
  }
  if (std::fabs(local.x) > width * 0.5f + margin || std::fabs(local.y) > height * 0.5f + margin)
    return std::nullopt;
  return SurfaceHit{t, local, ray.at(t)};
}

float ScreenGeometry::cornerZone() const {
  float dist = std::max(length(pose.position), 0.5f);  // rough: viewer near the origin
  float z = clampf(dist * 0.07f, 0.06f, 0.6f);
  return std::min(z, 0.3f * std::min(width, height));
}

ScreenGeometry::Handle ScreenGeometry::handleAt(Vec2 l, float grow) const {
  Handle out;
  float z = cornerZone() * grow;
  float hw = width * 0.5f, hh = height * 0.5f;
  // Distances past the edges on the corner's side (negative: inside).
  float u = std::fabs(l.x) - hw, v = std::fabs(l.y) - hh;
  if (u <= 0 && v <= 0) return out;  // the picture wins
  if (u < -kAlongEdge * z || v < -kAlongEdge * z) return out;  // along an edge, away from the corner
  float r = std::hypot(std::max(u, 0.f), std::max(v, 0.f));
  if (r > kRotateOut * z) return out;
  out.corner = l.y > 0 ? (l.x < 0 ? 0 : 1) : (l.x > 0 ? 2 : 3);
  out.rotate = r > kResizeOut * z;
  return out;
}

float ScreenGeometry::handleReach(float grow) const { return cornerZone() * grow * kRotateOut; }

void ScreenManipulator::beginMove(const ScreenPlacement& p, const Pose& anchor, const Ray& ray, float hitT) {
  Pose inv = anchor.inverse();
  Vec3 o = inv.transform(ray.origin);
  Vec3 d = normalize(inv.orientation.rotate(ray.dir));
  Vec3 hitPoint = o + d * hitT;
  mode_ = Mode::Move;
  dist_ = hitT;
  offsetLocal_ = p.orientation.conjugate().rotate(p.center - hitPoint);
}

void ScreenManipulator::updateMove(ScreenPlacement& p, const Pose& anchor, const Ray& ray, Vec3 eye,
                                   float stickPush, float dt, float notches) {
  if (mode_ != Mode::Move) return;
  Pose inv = anchor.inverse();
  Vec3 o = inv.transform(ray.origin);
  Vec3 d = normalize(inv.orientation.rotate(ray.dir));
  // The screen faces the head where it is now, not the anchor's origin.
  p.viewer = inv.transform(eye);
  // Thumbstick scales distance exponentially, so it feels the same near and far.
  // Nothing else changes the distance: the grabbed point stays at it along
  // the ray, however the hand moves or turns.
  dist_ *= std::exp(stickPush * dt * 1.4f + notches * 0.12f);
  Vec3 grab = o + d * std::max(dist_, 0.05f);
  // The grabbed point stays under the ray; the screen turns to face the
  // viewer about it. A few rounds settle the center and the facing
  // together; the orientation always comes fresh from the center.
  Quat q = p.orientation;
  Vec3 c = grab + q.rotate(offsetLocal_);
  for (int i = 0; i < 3; ++i) {
    q = faceViewer(c - p.viewer, p.roll);
    c = grab + q.rotate(offsetLocal_);
  }
  Vec3 v = c - p.viewer;
  float cd = length(v);
  if (cd < kMinDistance) c = p.viewer + normalize(v) * kMinDistance;
  if (cd > kMaxDistance) c = p.viewer + normalize(v) * kMaxDistance;
  p.center = c;
  p.face();
  p.clampSize();
}

void ScreenManipulator::beginResize(const ScreenPlacement& p, const ScreenGeometry& g, int corner, Vec2 hitLocal) {
  mode_ = Mode::Resize;
  corner_ = corner;
  // Hits stay on the surface as it was at the press: a curved screen's
  // radius can follow its width, and hitting the resized surface would
  // feed the resize back into itself.
  geom0_ = g;
  width0_ = p.width;
  half0_ = {g.width * 0.5f, g.height * 0.5f};
  float sx = (corner == 1 || corner == 2) ? 1.f : -1.f;
  float sy = (corner == 0 || corner == 1) ? 1.f : -1.f;
  grabDelta_ = {hitLocal.x - sx * half0_.x, hitLocal.y - sy * half0_.y};
}

void ScreenManipulator::updateResize(ScreenPlacement& p, const ScreenGeometry&, const Ray& ray) {
  if (mode_ != Mode::Resize) return;
  auto h = geom0_.hit(ray, 1e6f);
  if (!h) return;
  float sx = (corner_ == 1 || corner_ == 2) ? 1.f : -1.f;
  float sy = (corner_ == 0 || corner_ == 1) ? 1.f : -1.f;
  Vec2 q{sx * (h->local.x - grabDelta_.x), sy * (h->local.y - grabDelta_.y)};
  // Project onto the corner diagonal: one scale factor keeps the aspect.
  float s = (q.x * half0_.x + q.y * half0_.y) / (half0_.x * half0_.x + half0_.y * half0_.y);
  p.width = clampWidth(width0_ * s, length(p.center - p.viewer));
}

void ScreenManipulator::beginRotate(const ScreenPlacement& p, const ScreenGeometry& g, Vec2 hitLocal) {
  mode_ = Mode::Rotate;
  geom0_ = g;
  roll0_ = p.roll;
  lastAngle_ = std::atan2(hitLocal.y, hitLocal.x);
  turned_ = 0;
}

bool ScreenManipulator::updateRotate(ScreenPlacement& p, const Ray& ray) {
  if (mode_ != Mode::Rotate) return false;
  // Hits stay on the surface as it was at the press, as for a resize.
  auto h = geom0_.hit(ray, 1e6f);
  if (!h || std::hypot(h->local.x, h->local.y) < geom0_.cornerZone() * 0.5f) return false;  // too near the center to tell
  float a = std::atan2(h->local.y, h->local.x);
  turned_ += wrapAngle(a - lastAngle_);
  lastAngle_ = a;
  float r = snapRoll(roll0_ + turned_);
  if (std::fabs(wrapAngle(r - p.roll)) < 1e-4f) return false;
  p.roll = r;
  p.face();
  return true;
}

}  // namespace mt
