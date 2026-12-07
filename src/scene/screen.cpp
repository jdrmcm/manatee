#include "scene/screen.h"

#include <cmath>

namespace mt {

void ScreenPlacement::save(Config& c) const {
  c.setFloat("screen.x", center.x);
  c.setFloat("screen.y", center.y);
  c.setFloat("screen.z", center.z);
  c.setFloat("screen.qx", orientation.x);
  c.setFloat("screen.qy", orientation.y);
  c.setFloat("screen.qz", orientation.z);
  c.setFloat("screen.qw", orientation.w);
  c.setFloat("screen.width", width);
  c.setBool("screen.curved", curved);
}

void ScreenPlacement::load(const Config& c) {
  if (!c.has("screen.width")) return;
  center = {c.getFloat("screen.x", center.x), c.getFloat("screen.y", center.y), c.getFloat("screen.z", center.z)};
  orientation = Quat{c.getFloat("screen.qx", 0), c.getFloat("screen.qy", 0), c.getFloat("screen.qz", 0),
                     c.getFloat("screen.qw", 1)}.normalized();
  width = clampf(c.getFloat("screen.width", width), ScreenManipulator::kMinWidth, ScreenManipulator::kMaxWidth);
  curved = c.getBool("screen.curved", curved);
  float d = length(center);
  if (!(d > ScreenManipulator::kMinDistance * 0.9f) || !(d < ScreenManipulator::kMaxDistance * 1.1f)) *this = {};
}

ScreenPlacement presetPlacement(Preset p, bool curved) {
  ScreenPlacement s;
  s.curved = curved;
  switch (p) {
    case Preset::Seat:
      s.center = {0, -0.12f, -1.25f};
      s.width = 1.3f;
      break;
    case Preset::Cinema:
      s.center = {0, 0.7f, -9.0f};
      s.width = 12.5f;
      break;
    case Preset::Bed:
      s.center = {0, 2.0f, 0};
      s.width = 2.6f;
      s.orientation = lookRotation({0, 1, 0}, {0, 0, 1});
      return s;
  }
  s.orientation = faceViewer(s.center, {});
  return s;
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

Quat faceViewer(Vec3 center, Quat current) {
  Vec3 fwd = normalize(center);  // from the viewer (origin) to the screen
  Vec3 up{0, 1, 0};
  if (std::fabs(fwd.y) > 0.85f) {
    // Overhead or underfoot: keep the screen's own up so it does not spin.
    up = current.rotate({0, 1, 0});
    up = normalize(up - fwd * dot(up, fwd));
    if (length(up) < 1e-3f) up = {0, 0, 1};
  }
  return lookRotation(fwd, up);
}

ScreenGeometry ScreenGeometry::make(const ScreenPlacement& p, const Pose& anchor, float aspect, float curveAmount) {
  ScreenGeometry g;
  g.pose = anchor * Pose{p.center, p.orientation};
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

int ScreenGeometry::cornerAt(Vec2 l) const {
  float z = cornerZone();
  float hw = width * 0.5f, hh = height * 0.5f;
  if (std::fabs(l.x) < hw - z || std::fabs(l.y) < hh - z) return -1;
  if (l.y > 0) return l.x < 0 ? 0 : 1;
  return l.x > 0 ? 2 : 3;
}

void ScreenManipulator::beginMove(const ScreenPlacement& p, const Pose& anchor, const Ray& ray, float hitT) {
  Pose inv = anchor.inverse();
  Vec3 o = inv.transform(ray.origin);
  Vec3 d = normalize(inv.orientation.rotate(ray.dir));
  Vec3 hitPoint = o + d * hitT;
  mode_ = Mode::Move;
  dist0_ = hitT;
  distScale_ = 1;
  origin0_ = o;
  dir0_ = d;
  offsetLocal_ = p.orientation.conjugate().rotate(p.center - hitPoint);
}

void ScreenManipulator::updateMove(ScreenPlacement& p, const Pose& anchor, const Ray& ray, float stickPush,
                                   float dt, float notches) {
  if (mode_ != Mode::Move) return;
  Pose inv = anchor.inverse();
  Vec3 o = inv.transform(ray.origin);
  Vec3 d = normalize(inv.orientation.rotate(ray.dir));
  // Thumbstick scales distance exponentially, so it feels the same near and far.
  distScale_ *= std::exp(stickPush * dt * 1.4f + notches * 0.12f);
  // Hand motion along the original ray adds a boosted push or pull.
  float hand = dot(o - origin0_, dir0_) * kHandGain;
  float dist = (dist0_ + hand) * distScale_;
  Vec3 grab = o + d * std::max(dist, 0.05f);
  Quat q = p.orientation;
  Vec3 c = grab + q.rotate(offsetLocal_);
  for (int i = 0; i < 2; ++i) {
    q = faceViewer(c, q);
    c = grab + q.rotate(offsetLocal_);
  }
  float cd = length(c);
  if (cd < kMinDistance) c = normalize(c) * kMinDistance;
  if (cd > kMaxDistance) c = normalize(c) * kMaxDistance;
  p.center = c;
  p.orientation = faceViewer(c, q);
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
  p.width = clampf(width0_ * s, kMinWidth, kMaxWidth);
}

}  // namespace mt
