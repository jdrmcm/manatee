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

// The environment behind the screen. Void is plain black. Cinema is a dark
// room traced in the shader: walls, a floor, rows of seats, sconces and
// aisle lights, lit softly by the picture (a 2x1 average of the screen) and
// by house lights that dim while a film plays. Passthrough fades all of it
// out: XR writes alpha for the ALPHA_BLEND blend mode, the desktop mixes in
// a grey stand-in for the camera picture.
const char* kEnvFS = R"(
in vec2 v_ndc;
uniform mat4 u_invViewProj;
uniform vec3 u_eye;
uniform mat4 u_toRoom;
uniform int u_env;
uniform float u_ambient;
uniform float u_pass;
uniform int u_sim;
uniform sampler2D u_light;
uniform int u_hasLight;
uniform vec3 u_scrC, u_scrX, u_scrY;
out vec4 o_color;

const vec3 RMIN = vec3(-7.5, -1.2, -11.0);
const vec3 RMAX = vec3(7.5, 4.6, 5.5);
const float SEAT_X = 5.8;

vec3 safeDir(vec3 d) {
  return vec3(abs(d.x) < 1e-5 ? 1e-5 : d.x, abs(d.y) < 1e-5 ? 1e-5 : d.y, abs(d.z) < 1e-5 ? 1e-5 : d.z);
}

// Where a ray from inside the room leaves it, and the wall's normal.
float roomExit(vec3 o, vec3 d, out vec3 n) {
  vec3 t1 = (RMAX - o) / d, t0 = (RMIN - o) / d;
  vec3 te = max(t0, t1);
  float t = min(min(te.x, te.y), te.z);
  if (t == te.x) n = vec3(-sign(d.x), 0.0, 0.0);
  else if (t == te.y) n = vec3(0.0, -sign(d.y), 0.0);
  else n = vec3(0.0, 0.0, -sign(d.z));
  return t;
}

void boxHit(vec3 o, vec3 d, vec3 bmin, vec3 bmax, inout float best, inout vec3 nb, inout int hit, int id) {
  vec3 t0 = (bmin - o) / d, t1 = (bmax - o) / d;
  vec3 tn3 = min(t0, t1), tf3 = max(t0, t1);
  float tn = max(max(tn3.x, tn3.y), tn3.z);
  float tf = min(min(tf3.x, tf3.y), tf3.z);
  if (tn > tf || tn <= 0.0 || tn >= best) return;
  best = tn;
  hit = id;
  if (tn == tn3.x) nb = vec3(-sign(d.x), 0.0, 0.0);
  else if (tn == tn3.y) nb = vec3(0.0, -sign(d.y), 0.0);
  else nb = vec3(0.0, 0.0, -sign(d.z));
}

float glow(vec2 p, vec2 c, float r) { vec2 q = p - c; return exp(-dot(q, q) / (r * r)); }

vec3 screenLight(vec3 p, vec3 n) {
  if (u_hasLight == 0) return vec3(0.0);
  vec3 L = u_scrC - p;
  float d2 = max(dot(L, L), 0.04);
  vec3 ld = L * inversesqrt(d2);
  vec3 sn = normalize(cross(u_scrX, u_scrY));
  float area = 4.0 * length(u_scrX) * length(u_scrY);
  float facing = max(dot(sn, -ld), 0.0);
  float lam = max(dot(n, ld), 0.0);
  float s = clamp(dot(p - u_scrC, u_scrX) / max(dot(u_scrX, u_scrX), 1e-4) * 0.5 + 0.5, 0.0, 1.0);
  vec3 c = mix(texelFetch(u_light, ivec2(0, 0), 0).rgb, texelFetch(u_light, ivec2(1, 0), 0).rgb, s);
  return c * lam * (0.2 + 0.8 * facing) * area / (d2 * 3.14159 + area) * 3.0;
}

vec3 cinema(vec3 o, vec3 d) {
  vec3 n;
  float t = roomExit(o, d, n);
  int hit = -1;
  // Seat rows: the viewer's own row and two behind (z > 0), seven in front.
  // Each is a thin back and a lower cushion.
  for (int k = -2; k <= 7; ++k) {
    float back = k <= 0 ? 0.9 + float(-k) * 1.1 : -0.75 - float(k - 1) * 1.1;
    boxHit(o, d, vec3(-SEAT_X, RMIN.y + 0.2, back - 0.14), vec3(SEAT_X, -0.32, back), t, n, hit, 1);
    boxHit(o, d, vec3(-SEAT_X, RMIN.y, back - 0.62), vec3(SEAT_X, RMIN.y + 0.46, back - 0.1), t, n, hit, 2);
  }
  vec3 p = o + d * t;
  vec3 albedo, emit = vec3(0.0);
  vec3 warm = vec3(1.0, 0.72, 0.45);
  if (hit >= 0) {
    // Upholstery, darker in the gaps between seats.
    float f = fract((p.x + SEAT_X) / 0.58);
    float gap = smoothstep(0.0, 0.06, f) * smoothstep(1.0, 0.94, f);
    albedo = vec3(0.055, 0.014, 0.017) * mix(0.25, 1.0, gap);
  } else if (n.y > 0.5) {
    // Floor: carpet, aisle lights by every row.
    albedo = vec3(0.030, 0.022, 0.024);
    float lights = 0.0;
    for (int k = -2; k <= 7; ++k) {
      float z = (k <= 0 ? 0.9 + float(-k) * 1.1 : -0.75 - float(k - 1) * 1.1) + 0.25;
      lights += glow(p.xz, vec2(-6.4, z), 0.05) + glow(p.xz, vec2(6.4, z), 0.05);
    }
    emit += warm * lights * 0.35;
  } else if (n.y < -0.5) {
    albedo = vec3(0.018);
  } else if (n.z > 0.5) {
    albedo = vec3(0.012);  // velour around the screen
  } else {
    // Side and back walls: acoustic panels with fine grooves, sconces.
    vec2 w = abs(n.x) > 0.5 ? p.zy : p.xy;
    float panel = smoothstep(0.0, 0.03, fract(w.x / 1.6)) * smoothstep(0.0, 0.03, fract((w.y - RMIN.y) / 1.45));
    albedo = vec3(0.050, 0.044, 0.042) * mix(0.55, 1.0, panel);
    if (abs(n.x) > 0.5) {
      float s = 0.0;
      for (int i = 0; i < 4; ++i) {
        vec2 c = vec2(-8.0 + float(i) * 3.6, 2.3);
        s += glow(w, c, 0.12) * 0.5 + glow(w + vec2(0.0, -0.35), c, 0.7) * 0.06;
      }
      emit += warm * s * (0.04 + 0.96 * u_ambient) * 0.35;
    }
  }
  vec3 light = warm * 0.08 * u_ambient * (0.55 + 0.45 * max(n.y, 0.0)) + vec3(0.0015);
  light += screenLight(p, n);
  return albedo * light * 4.0 + emit;
}

// Stand-in for the camera picture on the desktop: a plain grey room.
vec3 standIn(vec3 o, vec3 d) {
  vec3 n;
  float t = roomExit(o, d, n);
  vec3 p = o + d * t;
  float l = n.y > 0.5 ? 0.05 : n.y < -0.5 ? 0.16 : 0.10;
  l *= 0.8 + 0.2 * smoothstep(0.0, 0.05, fract(p.x * 0.5)) * smoothstep(0.0, 0.05, fract(p.z * 0.5));
  return vec3(l);
}

void main() {
  vec4 far = u_invViewProj * vec4(v_ndc, 1.0, 1.0);
  vec3 dir = normalize(far.xyz / far.w - u_eye);
  vec3 o = (u_toRoom * vec4(u_eye, 1.0)).xyz;
  o = clamp(o, RMIN + 0.05, RMAX - 0.05);
  vec3 d = safeDir(normalize(mat3(u_toRoom) * dir));
  vec3 c = u_env == 1 ? cinema(o, d) : vec3(0.0);
  if (u_sim == 1)
    o_color = vec4(mix(c, standIn(o, d), u_pass), 1.0);
  else
    o_color = vec4(c * (1.0 - u_pass), 1.0 - u_pass);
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
out vec4 o_color;
void main() {
  vec4 c = texture(u_tex, v_uv);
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

// params: x = kind (0 round rect, 1 disc, 2 ray), y = half width, z = half height, w = radius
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
  glUniform1i(env_.loc("u_light"), 0);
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
  if (f.environment != Environment::Cinema && (f.passthrough <= 0.001f || !sim)) {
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
  Mat4 toRoom = Mat4::fromPose(f.room.inverse());
  glUniformMatrix4fv(env_.loc("u_toRoom"), 1, GL_FALSE, toRoom.m);
  glUniform1i(env_.loc("u_env"), f.environment == Environment::Cinema ? 1 : 0);
  glUniform1f(env_.loc("u_ambient"), f.ambient);
  glUniform1f(env_.loc("u_pass"), f.passthrough);
  glUniform1i(env_.loc("u_sim"), sim ? 1 : 0);
  glUniform1i(env_.loc("u_hasLight"), f.screenLight ? 1 : 0);
  Vec3 c = f.room.inverseTransform(f.screenCenter);
  Quat ic = f.room.orientation.conjugate();
  Vec3 hx = ic.rotate(f.screenHalfX), hy = ic.rotate(f.screenHalfY);
  glUniform3f(env_.loc("u_scrC"), c.x, c.y, c.z);
  glUniform3f(env_.loc("u_scrX"), hx.x, hx.y, hx.z);
  glUniform3f(env_.loc("u_scrY"), hy.x, hy.y, hy.z);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, f.screenLight);
  glBindVertexArray(emptyVao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

void SceneRenderer::drawLayer(const Layer& l, const Mat4& viewProj) {
  GLuint tex = !l.surface ? 0 : drawShown_ ? l.surface->shownTexture() : l.surface->sampleTexture();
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
    float kind = s.kind == OverlayShape::Kind::Disc ? 1.f : 0.f;
    Vec2 hs{s.size.x * 0.5f, s.size.y * 0.5f};
    // Grow the quad a little so edge antialiasing has room.
    float g = std::max(hs.x, hs.y) * 0.15f;
    Vec2 e{hs.x + g, hs.y + g};
    Vec2 corners[4] = {{-e.x, -e.y}, {e.x, -e.y}, {e.x, e.y}, {-e.x, e.y}};
    Vec3 w[4];
    for (int i = 0; i < 4; ++i) w[i] = s.pose.transform({corners[i].x, corners[i].y, 0});
    int idx[6] = {0, 1, 2, 0, 2, 3};
    for (int i : idx) push(w[i], corners[i], s.color, kind, hs, s.radius);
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
                             bool allLayers) {
  drawEnvironment(view, proj, eye, f);
  Mat4 vp = proj * view;
  for (const Layer& l : f.layers)
    if (allLayers || l.inProjection) drawLayer(l, vp);
  if (allLayers) drawOverlay(f.overlay, vp, eye);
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
