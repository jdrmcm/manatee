#include "gfx/scene_renderer.h"

#include <cmath>
#include <cstddef>
#include <vector>

#include "core/log.h"

namespace mt {

namespace {

const char* kFullscreenVS = R"(
out vec2 v_ndc;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
  v_ndc = p;
  gl_Position = vec4(p, 0.0, 1.0);
}
)";

// The environment behind the screen: black for Void, else a panorama
// looked up by direction alone, as if on a sphere infinitely far away, so
// it always sits behind the screen and has no parallax. The mip level
// comes from derivatives that skip the jump where the longitude wraps,
// so the seam shows no line. Passthrough fades it out: XR writes alpha
// for the ALPHA_BLEND blend mode, the desktop mixes in a grey stand-in for
// the camera picture.
const char* kEnvFS = R"(
in vec2 v_ndc;
uniform mat4 u_invViewProj;
uniform vec3 u_eye;
uniform mat4 u_toPano;
uniform sampler2D u_pano;
uniform float u_level;
uniform float u_pass;
uniform int u_sim;
out vec4 o_color;
const float PI = 3.14159265;

// Stand-in for the camera picture on the desktop: a dim grey room.
vec3 standIn(vec3 d) {
  float l = d.y < -0.25 ? 0.16 : d.y > 0.6 ? 0.05 : 0.10;
  return vec3(l);
}

void main() {
  vec4 far = u_invViewProj * vec4(v_ndc, 1.0, 1.0);
  vec3 dir = normalize(far.xyz / far.w - u_eye);
  vec3 d = normalize(mat3(u_toPano) * dir);
  vec3 c = vec3(0.0);
  if (u_level > 0.0) {
    float u = 0.5 + atan(d.x, -d.z) / (2.0 * PI);
    float v = 0.5 - asin(clamp(d.y, -1.0, 1.0)) / PI;
    float u2 = fract(u + 0.5);
    vec2 dx = vec2(dFdx(u), dFdx(v)), dy = vec2(dFdy(u), dFdy(v));
    float dx2 = dFdx(u2), dy2 = dFdy(u2);
    if (abs(dx2) < abs(dx.x)) dx.x = dx2;
    if (abs(dy2) < abs(dy.x)) dy.x = dy2;
    c = textureGrad(u_pano, vec2(u, v), dx, dy).rgb * u_level;
  }
  if (u_sim == 1)
    o_color = vec4(mix(c, standIn(d), u_pass), 1.0);
  else
    o_color = vec4(c * (1.0 - u_pass), 1.0 - u_pass);
}
)";

// A 180 or 360 degree video, looked up by direction like the panorama.
// `u_rect` is this eye's part of the texture. The mip level comes from the
// angle one pixel covers, which is even over the whole sphere: no line at
// the back, where the longitude wraps, and no smear at the poles. Lookups
// stay far enough inside the part that filtering never reaches the other
// eye's picture. A 180 degree picture ends in black.
const char* kSphereFS = R"(
in vec2 v_ndc;
uniform mat4 u_invViewProj;
uniform vec3 u_eye;
uniform mat4 u_toVideo;
uniform sampler2D u_tex;
uniform vec4 u_rect;  // x, y, width, height
uniform int u_half;   // 180 degrees
out vec4 o_color;
const float PI = 3.14159265;
void main() {
  vec4 far = u_invViewProj * vec4(v_ndc, 1.0, 1.0);
  vec3 dir = normalize(far.xyz / far.w - u_eye);
  vec3 d = normalize(mat3(u_toVideo) * dir);
  float span = u_half == 1 ? PI : 2.0 * PI;
  vec2 uv = vec2(0.5 + atan(d.x, -d.z) / span, 0.5 + asin(clamp(d.y, -1.0, 1.0)) / PI);
  vec2 size = vec2(textureSize(u_tex, 0));
  float angle = max(length(dFdx(d)), length(dFdy(d)));
  float texels = max(angle * u_rect.w * size.y / PI, 1.0);
  vec2 pad = min(1.5 * texels / size, u_rect.zw * 0.25);
  vec2 at = clamp(u_rect.xy + uv * u_rect.zw, u_rect.xy + pad, u_rect.xy + u_rect.zw - pad);
  vec3 c = textureLod(u_tex, at, log2(texels)).rgb;
  if (u_half == 1) c *= clamp(0.5 - d.z / max(fwidth(d.z), 1e-6), 0.0, 1.0);
  o_color = vec4(c, 1.0);
}
)";

const char* kSurfaceVS = R"(
in vec2 a_uv;
uniform mat4 u_viewProj;
uniform mat4 u_model;
uniform vec3 u_size;  // width, height, radius (0 = flat)
out vec2 v_uv;
void main() {
  vec3 p;
  if (u_size.z <= 0.0) {
    p = vec3((a_uv.x - 0.5) * u_size.x, (a_uv.y - 0.5) * u_size.y, 0.0);
  } else {
    float th = (a_uv.x - 0.5) * u_size.x / u_size.z;
    p = vec3(u_size.z * sin(th), (a_uv.y - 0.5) * u_size.y, u_size.z - u_size.z * cos(th));
  }
  v_uv = a_uv;
  gl_Position = u_viewProj * u_model * vec4(p, 1.0);
}
)";

const char* kSurfaceFS = R"(
in vec2 v_uv;
uniform sampler2D u_tex;
uniform float u_opaque;
uniform vec4 u_rect;  // the part of the texture to show: x, y, width, height
out vec4 o_color;
void main() {
  vec4 c;
  if (u_rect.z >= 1.0 && u_rect.w >= 1.0) {
    c = texture(u_tex, v_uv);
  } else {
    // One eye's part: filtering must not reach the other's.
    vec2 uv = u_rect.xy + v_uv * u_rect.zw;
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    vec2 pad = max(0.5 / vec2(textureSize(u_tex, 0)), max(abs(dx), abs(dy)));
    c = textureGrad(u_tex, clamp(uv, u_rect.xy + pad, u_rect.xy + u_rect.zw - pad), dx, dy);
  }
  if (u_opaque > 0.5) c.a = 1.0;
  o_color = c;
}
)";

const char* kOverlayVS = R"(
in vec3 a_pos; in vec2 a_local; in vec4 a_color; in vec4 a_params;
uniform mat4 u_viewProj;
out vec2 v_local; out vec4 v_color; out vec4 v_params;
void main() {
  v_local = a_local; v_color = a_color; v_params = a_params;
  gl_Position = u_viewProj * vec4(a_pos, 1.0);
}
)";

// params: x = kind (0 round rect, 1 disc, 2 ray, 3 arc), y = half width, z = half height, w = radius
// (arc: y = radius, z = half thickness, w = half aperture about +x)
const char* kOverlayFS = R"(
in vec2 v_local; in vec4 v_color; in vec4 v_params;
out vec4 o_color;
vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)); }
void main() {
  int kind = int(v_params.x + 0.5);
  vec2 hs = v_params.yz;
  float a = 1.0;
  vec3 rgb = toLinear(v_color.rgb);
  if (kind == 0) {
    vec2 q = abs(v_local) - hs + v_params.w;
    float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - v_params.w;
    float aa = fwidth(d);
    a = clamp(0.5 - d / max(aa, 1e-6), 0.0, 1.0);
  } else if (kind == 1) {
    float r = length(v_local);
    float d = r - hs.x;
    float aa = fwidth(r);
    a = clamp(0.5 - d / max(aa, 1e-6), 0.0, 1.0);
    // Dark rim so the cursor reads on bright video.
    float rim = smoothstep(hs.x * 0.62, hs.x * 0.72, r);
    rgb = mix(rgb, vec3(0.02), rim * 0.85);
  } else if (kind == 3) {
    // Arc with round ends.
    float r = length(v_local);
    float ang = abs(atan(v_local.y, v_local.x));
    vec2 end = hs.x * vec2(cos(v_params.w), sin(v_params.w));
    vec2 p = vec2(v_local.x, abs(v_local.y));
    float d = ang <= v_params.w ? abs(r - hs.x) - hs.y : length(p - end) - hs.y;
    float aa = fwidth(d);
    a = clamp(0.5 - d / max(aa, 1e-6), 0.0, 1.0);
  } else {
    // Ray: fade along its length (local.y 0 at origin, 1 at the end) and across.
    float across = 1.0 - smoothstep(0.55, 1.0, abs(v_local.x));
    a = across * mix(0.15, 1.0, smoothstep(0.0, 0.25, v_local.y));
  }
  a *= v_color.a;
  o_color = vec4(rgb * a, a);
}
)";

const char* kBlitFS = R"(
in vec2 v_ndc;
uniform sampler2D u_tex;
out vec4 o_color;
vec3 toSrgb(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c)); }
void main() {
  vec4 c = texture(u_tex, v_ndc * 0.5 + 0.5);
  o_color = vec4(toSrgb(c.rgb), 1.0);
}
)";

}  // namespace

bool SceneRenderer::init() {
  if (!env_.build("env", kFullscreenVS, kEnvFS, "")) return false;
  env_.use();
  glUniform1i(env_.loc("u_pano"), 0);
  if (!sphere_.build("sphere", kFullscreenVS, kSphereFS, "")) return false;
  sphere_.use();
  glUniform1i(sphere_.loc("u_tex"), 0);
  if (!surface_.build("surface", kSurfaceVS, kSurfaceFS, "a_uv")) return false;
  if (!overlay_.build("overlay", kOverlayVS, kOverlayFS, "a_pos,a_local,a_color,a_params")) return false;
  if (!blit_.build("blit", kFullscreenVS, kBlitFS, "")) return false;
  surface_.use();
  glUniform1i(surface_.loc("u_tex"), 0);
  blit_.use();
  glUniform1i(blit_.loc("u_tex"), 0);

  glGenVertexArrays(1, &emptyVao_);

  // Surface grid: 64 columns, 1 row, as a triangle strip.
  std::vector<float> grid;
  const int cols = 64;
  for (int i = 0; i <= cols; ++i) {
    float u = float(i) / cols;
    grid.insert(grid.end(), {u, 0.f, u, 1.f});
  }
  gridCount_ = (cols + 1) * 2;
  glGenVertexArrays(1, &gridVao_);
  glGenBuffers(1, &gridVbo_);
  glBindVertexArray(gridVao_);
  glBindBuffer(GL_ARRAY_BUFFER, gridVbo_);
  glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(grid.size() * sizeof(float)), grid.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

  glGenVertexArrays(1, &overlayVao_);
  glGenBuffers(1, &overlayVbo_);
  glBindVertexArray(overlayVao_);
  glBindBuffer(GL_ARRAY_BUFFER, overlayVbo_);
  const GLsizei stride = 13 * sizeof(float);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, nullptr);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(3 * sizeof(float)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(5 * sizeof(float)));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(9 * sizeof(float)));
  glBindVertexArray(0);
  return true;
}

void SceneRenderer::drawEnvironment(const Mat4& view, const Mat4& proj, Vec3 eye, const SceneFrame& f) {
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  bool sim = simulatePassthrough_;
  bool pano = f.panorama && f.panoramaLevel > 0.001f && f.passthrough < 0.999f;
  if (!pano && (f.passthrough <= 0.001f || !sim)) {
    // Black, or black fading to the real world: no shader needed.
    float a = sim ? 1.f : 1.f - f.passthrough;
    glClearColor(0, 0, 0, a);
    glClear(GL_COLOR_BUFFER_BIT);
    return;
  }
  Mat4 inv = invert(proj * view);
  env_.use();
  glUniformMatrix4fv(env_.loc("u_invViewProj"), 1, GL_FALSE, inv.m);
  glUniform3f(env_.loc("u_eye"), eye.x, eye.y, eye.z);
  // World directions into the panorama's frame: the room's turn, then the
  // panorama's own.
  Quat q = f.room.orientation * Quat::axisAngle({0, 1, 0}, f.panoramaYaw);
  Mat4 toPano = Mat4::fromPose({{}, q.conjugate()});
  glUniformMatrix4fv(env_.loc("u_toPano"), 1, GL_FALSE, toPano.m);
  glUniform1f(env_.loc("u_level"), pano ? f.panoramaLevel : 0.f);
  glUniform1f(env_.loc("u_pass"), f.passthrough);
  glUniform1i(env_.loc("u_sim"), sim ? 1 : 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, pano ? f.panorama : 0);
  glBindVertexArray(emptyVao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindTexture(GL_TEXTURE_2D, 0);
}

GLuint SceneRenderer::textureOf(const Surface* s) const {
  return !s ? 0 : drawShown_ ? s->shownTexture() : s->sampleTexture();
}

// One eye's part of the surface, in texture coordinates.
static void setEyeRect(GLint loc, const VideoLayout& l, int eyeIndex, const Surface& s) {
  PixelRect r = eyePixels(l, eyeIndex, s.width, s.height);
  glUniform4f(loc, float(r.x) / float(s.width), float(r.y) / float(s.height), float(r.w) / float(s.width),
              float(r.h) / float(s.height));
}

void SceneRenderer::drawSphere(const Mat4& view, const Mat4& proj, Vec3 eye, const SceneFrame& f, int eyeIndex) {
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  GLuint tex = textureOf(f.sphere);
  if (!tex) {
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    return;
  }
  Mat4 inv = invert(proj * view);
  sphere_.use();
  glUniformMatrix4fv(sphere_.loc("u_invViewProj"), 1, GL_FALSE, inv.m);
  glUniform3f(sphere_.loc("u_eye"), eye.x, eye.y, eye.z);
  Mat4 toVideo = Mat4::fromPose({{}, f.sphereTurn.conjugate()});
  glUniformMatrix4fv(sphere_.loc("u_toVideo"), 1, GL_FALSE, toVideo.m);
  setEyeRect(sphere_.loc("u_rect"), f.sphereLayout, eyeIndex, *f.sphere);
  glUniform1i(sphere_.loc("u_half"), f.sphereLayout.projection == Projection::Sphere180 ? 1 : 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glBindVertexArray(emptyVao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindTexture(GL_TEXTURE_2D, 0);
}

void SceneRenderer::drawLayer(const Layer& l, const Mat4& viewProj, int eyeIndex) {
  GLuint tex = textureOf(l.surface);
  if (!tex) return;
  if (l.blend) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  } else {
    glDisable(GL_BLEND);
  }
  surface_.use();
  Mat4 model = Mat4::fromPose(l.pose);
  float radius = 0;
  if (l.shape == Layer::Shape::Cylinder) {
    // Layer pose sits on the cylinder axis; move to the surface center.
    model = Mat4::fromPose(l.pose * Pose{{0, 0, -l.radius}, {}});
    radius = l.radius;
  }
  glUniformMatrix4fv(surface_.loc("u_viewProj"), 1, GL_FALSE, viewProj.m);
  glUniformMatrix4fv(surface_.loc("u_model"), 1, GL_FALSE, model.m);
  glUniform3f(surface_.loc("u_size"), l.width, l.height, radius);
  glUniform1f(surface_.loc("u_opaque"), l.blend ? 0.f : 1.f);
  setEyeRect(surface_.loc("u_rect"), l.layout, eyeIndex, *l.surface);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glBindVertexArray(gridVao_);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, gridCount_);
}

void SceneRenderer::drawOverlay(const std::vector<OverlayShape>& shapes, const Mat4& viewProj, Vec3 eye) {
  if (shapes.empty()) return;
  std::vector<float> v;
  v.reserve(shapes.size() * 6 * 13);
  auto push = [&](Vec3 p, Vec2 local, const Color& c, float kind, Vec2 hs, float radius) {
    v.insert(v.end(), {p.x, p.y, p.z, local.x, local.y, c.r, c.g, c.b, c.a, kind, hs.x, hs.y, radius});
  };
  for (const OverlayShape& s : shapes) {
    if (s.kind == OverlayShape::Kind::Ray) {
      Vec3 axis = s.b - s.a;
      if (length(axis) < 1e-4f) continue;
      Vec3 mid = (s.a + s.b) * 0.5f;
      Vec3 side = normalize(cross(axis, eye - mid)) * (s.width * 0.5f);
      Vec3 p0 = s.a - side, p1 = s.a + side, p2 = s.b + side, p3 = s.b - side;
      push(p0, {-1, 0}, s.color, 2, {}, 0);
      push(p1, {1, 0}, s.color, 2, {}, 0);
      push(p2, {1, 1}, s.color, 2, {}, 0);
      push(p0, {-1, 0}, s.color, 2, {}, 0);
      push(p2, {1, 1}, s.color, 2, {}, 0);
      push(p3, {-1, 1}, s.color, 2, {}, 0);
      continue;
    }
    bool arc = s.kind == OverlayShape::Kind::Arc;
    float kind = arc ? 3.f : s.kind == OverlayShape::Kind::Disc ? 1.f : 0.f;
    Vec2 hs = arc ? Vec2{s.radius, s.width * 0.5f} : Vec2{s.size.x * 0.5f, s.size.y * 0.5f};
    // Grow the quad a little so edge antialiasing has room.
    float ext = arc ? s.radius + s.width : std::max(hs.x, hs.y);
    float g = ext * 0.15f;
    Vec2 e = arc ? Vec2{ext + g, ext + g} : Vec2{hs.x + g, hs.y + g};
    Vec2 corners[4] = {{-e.x, -e.y}, {e.x, -e.y}, {e.x, e.y}, {-e.x, e.y}};
    Vec3 w[4];
    for (int i = 0; i < 4; ++i) w[i] = s.pose.transform({corners[i].x, corners[i].y, 0});
    int idx[6] = {0, 1, 2, 0, 2, 3};
    for (int i : idx) push(w[i], corners[i], s.color, kind, hs, arc ? s.aperture : s.radius);
  }
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  overlay_.use();
  glUniformMatrix4fv(overlay_.loc("u_viewProj"), 1, GL_FALSE, viewProj.m);
  glBindVertexArray(overlayVao_);
  glBindBuffer(GL_ARRAY_BUFFER, overlayVbo_);
  glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(float)), v.data(), GL_STREAM_DRAW);
  glDrawArrays(GL_TRIANGLES, 0, GLsizei(v.size() / 13));
  glBindVertexArray(0);
}

void SceneRenderer::drawView(const SceneFrame& f, const Mat4& view, const Mat4& proj, Vec3 eye,
                             bool allLayers, int eyeIndex) {
  if (f.sphere)
    drawSphere(view, proj, eye, f, eyeIndex);
  else
    drawEnvironment(view, proj, eye, f);
  Mat4 vp = proj * view;
  for (const Layer& l : f.layers)
    if (allLayers || l.inProjection) drawLayer(l, vp, eyeIndex);
  if (allLayers) drawOverlay(f.overlay, vp, eye);
}

void SceneRenderer::fade(float keep) {
  // The source colour is ignored: dst = dst * keep.
  glEnable(GL_BLEND);
  glBlendFunc(GL_ZERO, GL_CONSTANT_ALPHA);
  glBlendColor(0, 0, 0, keep);
  glDisable(GL_DEPTH_TEST);
  blit_.use();
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindVertexArray(emptyVao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

void SceneRenderer::encodeToDisplay(GLuint linearTexture) {
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  blit_.use();
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, linearTexture);
  glBindVertexArray(emptyVao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
}

Mat4 invert(const Mat4& a) {
  const float* m = a.m;
  float inv[16];
  inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
           m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
  inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
           m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
  inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
           m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
  inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
            m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
  inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
           m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
  inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
           m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
  inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
           m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
  inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
            m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
  inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
           m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
  inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
           m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
  inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
            m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
  inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
            m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
  inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
           m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
  inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
           m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
  inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
            m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
  inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] +
            m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
  float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
  Mat4 r;
  if (std::fabs(det) < 1e-12f) return r;
  for (int i = 0; i < 16; ++i) r.m[i] = inv[i] / det;
  return r;
}

}  // namespace mt
