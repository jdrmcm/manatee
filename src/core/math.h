// Small vector, quaternion and matrix types. Right-handed, Y up, -Z forward
// (the OpenXR convention). Matrices are column-major like GL.
#pragma once

#include <algorithm>
#include <cmath>

namespace mt {

constexpr float kPi = 3.14159265358979f;

inline float clampf(float v, float lo, float hi) { return std::min(std::max(v, lo), hi); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
constexpr float radians(float deg) { return deg * kPi / 180.0f; }
constexpr float degrees(float rad) { return rad * 180.0f / kPi; }

struct Vec2 {
  float x = 0, y = 0;
  Vec2() = default;
  constexpr Vec2(float x_, float y_) : x(x_), y(y_) {}
  Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
  Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
  Vec2 operator*(float s) const { return {x * s, y * s}; }
  bool operator==(const Vec2&) const = default;
};

struct Vec3 {
  float x = 0, y = 0, z = 0;
  Vec3() = default;
  constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
  Vec3 operator+(Vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
  Vec3 operator-(Vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
  Vec3 operator-() const { return {-x, -y, -z}; }
  Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
  Vec3 operator/(float s) const { return {x / s, y / s, z / s}; }
  Vec3& operator+=(Vec3 o) { x += o.x; y += o.y; z += o.z; return *this; }
  Vec3& operator-=(Vec3 o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
  bool operator==(const Vec3&) const = default;
};

inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(Vec3 v) { return std::sqrt(dot(v, v)); }
inline Vec3 normalize(Vec3 v) {
  float l = length(v);
  return l > 1e-8f ? v / l : Vec3{0, 0, -1};
}
inline Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }

struct Vec4 {
  float x = 0, y = 0, z = 0, w = 0;
};

struct Quat {
  float x = 0, y = 0, z = 0, w = 1;

  static Quat axisAngle(Vec3 axis, float angle) {
    axis = normalize(axis);
    float s = std::sin(angle * 0.5f);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(angle * 0.5f)};
  }
  // Yaw around +Y, then pitch around the local +X.
  static Quat yawPitch(float yaw, float pitch) {
    return axisAngle({0, 1, 0}, yaw) * axisAngle({1, 0, 0}, pitch);
  }
  Quat operator*(const Quat& b) const {
    return {w * b.x + x * b.w + y * b.z - z * b.y, w * b.y - x * b.z + y * b.w + z * b.x,
            w * b.z + x * b.y - y * b.x + z * b.w, w * b.w - x * b.x - y * b.y - z * b.z};
  }
  Vec3 rotate(Vec3 v) const {
    Vec3 u{x, y, z};
    Vec3 t = cross(u, v) * 2.0f;
    return v + t * w + cross(u, t);
  }
  Quat conjugate() const { return {-x, -y, -z, w}; }
  Quat normalized() const {
    float l = std::sqrt(x * x + y * y + z * z + w * w);
    return l > 1e-8f ? Quat{x / l, y / l, z / l, w / l} : Quat{};
  }
};

inline Quat slerp(Quat a, Quat b, float t) {
  float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
  if (d < 0) { b = {-b.x, -b.y, -b.z, -b.w}; d = -d; }
  if (d > 0.9995f) {
    return Quat{lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.z, b.z, t), lerpf(a.w, b.w, t)}
        .normalized();
  }
  float th = std::acos(d), s = std::sin(th);
  float wa = std::sin((1 - t) * th) / s, wb = std::sin(t * th) / s;
  return {a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb};
}

// Rotation whose -Z axis points along `forward`, keeping +Y close to `up`.
inline Quat lookRotation(Vec3 forward, Vec3 up = {0, 1, 0}) {
  Vec3 f = normalize(forward);
  Vec3 z = -f;
  Vec3 xa = cross(up, z);
  if (length(xa) < 1e-5f) xa = cross(Vec3{0, 0, 1}, z);
  xa = normalize(xa);
  Vec3 ya = cross(z, xa);
  // Matrix columns xa, ya, z to quaternion.
  float m00 = xa.x, m11 = ya.y, m22 = z.z, tr = m00 + m11 + m22;
  Quat q;
  if (tr > 0) {
    float s = std::sqrt(tr + 1.0f) * 2;
    q = {(ya.z - z.y) / s, (z.x - xa.z) / s, (xa.y - ya.x) / s, 0.25f * s};
  } else if (m00 > m11 && m00 > m22) {
    float s = std::sqrt(1.0f + m00 - m11 - m22) * 2;
    q = {0.25f * s, (ya.x + xa.y) / s, (z.x + xa.z) / s, (ya.z - z.y) / s};
  } else if (m11 > m22) {
    float s = std::sqrt(1.0f + m11 - m00 - m22) * 2;
    q = {(ya.x + xa.y) / s, 0.25f * s, (z.y + ya.z) / s, (z.x - xa.z) / s};
  } else {
    float s = std::sqrt(1.0f + m22 - m00 - m11) * 2;
    q = {(z.x + xa.z) / s, (z.y + ya.z) / s, 0.25f * s, (xa.y - ya.x) / s};
  }
  return q.normalized();
}

struct Pose {
  Vec3 position;
  Quat orientation;
  Vec3 forward() const { return orientation.rotate({0, 0, -1}); }
  Vec3 up() const { return orientation.rotate({0, 1, 0}); }
  Vec3 right() const { return orientation.rotate({1, 0, 0}); }
  Vec3 transform(Vec3 p) const { return position + orientation.rotate(p); }
  Vec3 inverseTransform(Vec3 p) const { return orientation.conjugate().rotate(p - position); }
  Pose operator*(const Pose& child) const {
    return {transform(child.position), (orientation * child.orientation).normalized()};
  }
  Pose inverse() const {
    Quat ic = orientation.conjugate();
    return {ic.rotate(-position), ic};
  }
};

// The head moved to the point midway between the eyes, from each eye's
// offset in the head's frame. The orientation stays. A runtime's head
// origin can sit off that point (on a sensor, say), and the screen should
// face the eyes.
inline Pose eyeCenter(const Pose& head, Vec3 leftEye, Vec3 rightEye) {
  return {head.transform((leftEye + rightEye) * 0.5f), head.orientation};
}

struct Ray {
  Vec3 origin;
  Vec3 dir{0, 0, -1};
  Vec3 at(float t) const { return origin + dir * t; }
};

struct Mat4 {
  float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

  static Mat4 identity() { return {}; }
  float& at(int row, int col) { return m[col * 4 + row]; }
  float at(int row, int col) const { return m[col * 4 + row]; }

  Mat4 operator*(const Mat4& b) const {
    Mat4 r;
    for (int c = 0; c < 4; ++c)
      for (int rr = 0; rr < 4; ++rr) {
        float s = 0;
        for (int k = 0; k < 4; ++k) s += at(rr, k) * b.at(k, c);
        r.at(rr, c) = s;
      }
    return r;
  }
  static Mat4 fromPose(const Pose& p, Vec3 scale = {1, 1, 1}) {
    Mat4 r;
    Vec3 xa = p.orientation.rotate({scale.x, 0, 0});
    Vec3 ya = p.orientation.rotate({0, scale.y, 0});
    Vec3 za = p.orientation.rotate({0, 0, scale.z});
    r.m[0] = xa.x; r.m[1] = xa.y; r.m[2] = xa.z; r.m[3] = 0;
    r.m[4] = ya.x; r.m[5] = ya.y; r.m[6] = ya.z; r.m[7] = 0;
    r.m[8] = za.x; r.m[9] = za.y; r.m[10] = za.z; r.m[11] = 0;
    r.m[12] = p.position.x; r.m[13] = p.position.y; r.m[14] = p.position.z; r.m[15] = 1;
    return r;
  }
  static Mat4 view(const Pose& eye) { return fromPose(eye.inverse()); }
  // Asymmetric frustum from tangent angles (radians), GL clip space.
  static Mat4 projection(float left, float right, float up, float down, float n, float f) {
    float tl = std::tan(left), tr = std::tan(right), tu = std::tan(up), td = std::tan(down);
    float w = tr - tl, h = tu - td;
    Mat4 r;
    r.m[0] = 2 / w; r.m[1] = 0; r.m[2] = 0; r.m[3] = 0;
    r.m[4] = 0; r.m[5] = 2 / h; r.m[6] = 0; r.m[7] = 0;
    r.m[8] = (tr + tl) / w; r.m[9] = (tu + td) / h; r.m[10] = -(f + n) / (f - n); r.m[11] = -1;
    r.m[12] = 0; r.m[13] = 0; r.m[14] = -2 * f * n / (f - n); r.m[15] = 0;
    return r;
  }
  static Mat4 ortho(float l, float r_, float b, float t) {
    Mat4 r;
    r.m[0] = 2 / (r_ - l); r.m[5] = 2 / (t - b); r.m[10] = -1;
    r.m[12] = -(r_ + l) / (r_ - l); r.m[13] = -(t + b) / (t - b);
    return r;
  }
};

// Ray against a plane through `p` with normal `n`. Returns distance or -1.
inline float intersectPlane(const Ray& ray, Vec3 p, Vec3 n) {
  float d = dot(ray.dir, n);
  if (std::fabs(d) < 1e-6f) return -1;
  float t = dot(p - ray.origin, n) / d;
  return t >= 0 ? t : -1;
}

}  // namespace mt
