#include "gfx/painter.h"

#include <cmath>
#include <cstddef>

#include "core/log.h"

namespace mt {

namespace {

const char* kVS = R"(
in vec2 a_pos; in vec2 a_uv; in vec4 a_color; in vec2 a_local; in vec4 a_shape; in vec4 a_params;
uniform mat4 u_proj;
out vec2 v_uv; out vec4 v_color; out vec2 v_local; out vec4 v_shape; out vec4 v_params;
void main() {
  v_uv = a_uv; v_color = a_color; v_local = a_local; v_shape = a_shape; v_params = a_params;
  gl_Position = u_proj * vec4(a_pos, 0.0, 1.0);
}
)";

const char* kFS = R"(
in vec2 v_uv; in vec4 v_color; in vec2 v_local; in vec4 v_shape; in vec4 v_params;
uniform sampler2D u_atlas;
uniform sampler2D u_image;
out vec4 o_color;

float hash(vec2 p) {
  vec3 q = fract(vec3(p.xyx) * 0.1031);
  q += dot(q, q.yzx + 33.33);
  return fract((q.x + q.y) * q.z);
}
vec3 toLinear(vec3 c) {
  return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c));
}
float sdRoundRect(vec2 p, vec2 hs, float r) {
  vec2 q = abs(p) - hs + r;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
float sdSegment(vec2 p, vec2 a, vec2 b) {
  vec2 pa = p - a, ba = b - a;
  float h = clamp(dot(pa, ba) / dot(ba, ba), 0.0, 1.0);
  return length(pa - ba * h);
}
float sdTriangle(vec2 p, vec2 p0, vec2 p1, vec2 p2) {
  vec2 e0 = p1 - p0, e1 = p2 - p1, e2 = p0 - p2;
  vec2 v0 = p - p0, v1 = p - p1, v2 = p - p2;
  vec2 pq0 = v0 - e0 * clamp(dot(v0, e0) / dot(e0, e0), 0.0, 1.0);
  vec2 pq1 = v1 - e1 * clamp(dot(v1, e1) / dot(e1, e1), 0.0, 1.0);
  vec2 pq2 = v2 - e2 * clamp(dot(v2, e2) / dot(e2, e2), 0.0, 1.0);
  float s = sign(e0.x * e2.y - e0.y * e2.x);
  vec2 d = min(min(vec2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x)),
                   vec2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x))),
                   vec2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x)));
  return -sqrt(d.x) * sign(d.y);
}
float sdArc(vec2 p, float angle, float aperture, float ra, float rb) {
  // Rotate so the arc is centered on +y, then mirror.
  float c = cos(angle - 1.5707963), s = sin(angle - 1.5707963);
  p = vec2(c * p.x + s * p.y, -s * p.x + c * p.y);
  p.x = abs(p.x);
  vec2 sc = vec2(sin(aperture), cos(aperture));
  return ((sc.y * p.x > sc.x * p.y) ? length(p - sc * ra) : abs(length(p) - ra)) - rb;
}

void main() {
  int mode = int(v_params.x + 0.5);
  float soft = max(v_params.y, 1.0);
  float cov = 1.0;
  vec4 tex = vec4(1.0);
  if (mode == 0) {
    float d = sdRoundRect(v_local, v_shape.xy, v_shape.z);
    cov = clamp(0.5 - d / soft, 0.0, 1.0);
    if (v_params.y > 1.0) cov = cov * cov * (3.0 - 2.0 * cov);
  } else if (mode == 1) {
    float d = sdRoundRect(v_local, v_shape.xy, v_shape.z);
    float ring = abs(d + v_shape.w * 0.5) - v_shape.w * 0.5;
    cov = clamp(0.5 - ring, 0.0, 1.0);
  } else if (mode == 2) {
    cov = texture(u_atlas, v_uv).r;
    cov = pow(cov, 1.15);
  } else if (mode == 3) {
    tex = texture(u_image, v_uv);
    if (v_shape.z > 0.0) cov = clamp(0.5 - sdRoundRect(v_local, v_shape.xy, v_shape.z), 0.0, 1.0);
    if (v_params.z > 0.0) tex.rgb = max(tex.rgb + (hash(gl_FragCoord.xy) - 0.5) * v_params.z, 0.0);
  } else if (mode == 4) {
    float d = sdTriangle(v_local, v_shape.xy, v_shape.zw, v_params.zw) - v_params.y + 1.0;
    cov = clamp(0.5 - d, 0.0, 1.0);
  } else if (mode == 5) {
    float d = sdSegment(v_local, v_shape.xy, v_shape.zw) - v_params.z;
    cov = clamp(0.5 - d, 0.0, 1.0);
  } else if (mode == 6) {
    float d = sdArc(v_local, v_shape.z, v_shape.w, v_shape.x, v_shape.y);
    cov = clamp(0.5 - d, 0.0, 1.0);
  }
  float a = v_color.a * cov;
  vec3 rgb = toLinear(v_color.rgb);
  // Images are sampled from sRGB textures (already linear) or are linear,
  // with straight alpha.
  o_color = vec4(rgb * tex.rgb * (a * tex.a), a * tex.a);
}
)";

}  // namespace

bool Painter::init(FontSystem* fonts) {
  fonts_ = fonts;
  if (!prog_.build("painter", kVS, kFS, "a_pos,a_uv,a_color,a_local,a_shape,a_params")) return false;
  uProj_ = prog_.loc("u_proj");
  prog_.use();
  glUniform1i(prog_.loc("u_atlas"), 0);
  glUniform1i(prog_.loc("u_image"), 1);
  glGenVertexArrays(1, &vao_);
  glGenBuffers(1, &vbo_);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  const GLsizei stride = sizeof(Vertex);
  auto attr = [&](GLuint i, int n, size_t off) {
    glEnableVertexAttribArray(i);
    glVertexAttribPointer(i, n, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(off));
  };
  attr(0, 2, offsetof(Vertex, x));
  attr(1, 2, offsetof(Vertex, u));
  attr(2, 4, offsetof(Vertex, r));
  attr(3, 2, offsetof(Vertex, lx));
  attr(4, 4, offsetof(Vertex, s0));
  attr(5, 4, offsetof(Vertex, mode));
  glBindVertexArray(0);
  return true;
}

void Painter::begin(int w, int h) {
  w_ = w;
  h_ = h;
  verts_.clear();
  image_ = 0;
  clips_.clear();
  opacity_.assign(1, 1.0f);
  offsets_.assign(1, Vec2{0, 0});
  fonts_->uploadIfDirty();
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  prog_.use();
  Mat4 proj = Mat4::ortho(0, float(w), float(h), 0);
  glUniformMatrix4fv(uProj_, 1, GL_FALSE, proj.m);
}

void Painter::end() {
  flush();
  glDisable(GL_SCISSOR_TEST);
}

Color Painter::applyOpacity(Color c) const { return c.withAlpha(opacity_.back()); }

void Painter::quad(const Rect& b0, Vec2 origin, Color c, const float shape[4], const float params[4],
                   Rect uv, const Color* corners) {
  if (verts_.size() > 60000) flush();
  Vec2 off = offsets_.back();
  Rect b = b0.offset(off.x, off.y);
  c = applyOpacity(c);
  if (!corners && c.a <= 0.001f) return;
  int corner = 0;
  const int cornerOrder[6] = {0, 1, 2, 0, 2, 3};  // TL TR BR, TL BR BL
  auto v = [&](float x, float y, float u, float vv) {
    Vertex vx{};
    vx.x = x; vx.y = y; vx.u = u; vx.v = vv;
    Color cc = corners ? applyOpacity(corners[cornerOrder[corner++]]) : c;
    vx.r = cc.r; vx.g = cc.g; vx.b = cc.b; vx.a = cc.a;
    vx.lx = x - off.x - origin.x; vx.ly = y - off.y - origin.y;
    vx.s0 = shape[0]; vx.s1 = shape[1]; vx.s2 = shape[2]; vx.s3 = shape[3];
    vx.mode = params[0]; vx.soft = params[1]; vx.p2 = params[2]; vx.p3 = params[3];
    verts_.push_back(vx);
  };
  float u0 = uv.x, v0 = uv.y, u1 = uv.x + uv.w, v1 = uv.y + uv.h;
  v(b.x, b.y, u0, v0);
  v(b.right(), b.y, u1, v0);
  v(b.right(), b.bottom(), u1, v1);
  v(b.x, b.y, u0, v0);
  v(b.right(), b.bottom(), u1, v1);
  v(b.x, b.bottom(), u0, v1);
}

void Painter::rect(const Rect& r, float radius, Color fill) {
  radius = std::min(radius, std::min(r.w, r.h) * 0.5f);
  float shape[4] = {r.w * 0.5f, r.h * 0.5f, radius, 0};
  float params[4] = {0, 0, 0, 0};
  quad(r.inset(-1), r.center(), fill, shape, params);
}

void Painter::rect(const Rect& r, float radius, Color top, Color bottom) {
  radius = std::min(radius, std::min(r.w, r.h) * 0.5f);
  float shape[4] = {r.w * 0.5f, r.h * 0.5f, radius, 0};
  float params[4] = {0, 0, 0, 0};
  Color corners[4] = {top, top, bottom, bottom};
  quad(r.inset(-1), r.center(), top, shape, params, {0, 0, 0, 0}, corners);
}

void Painter::gradient(const Rect& r, Color from, Color to, bool vertical) {
  // Hard edges (shape larger than the quad), so gradients tile without seams.
  float shape[4] = {r.w * 0.5f + 2, r.h * 0.5f + 2, 0, 0};
  float params[4] = {0, 0, 0, 0};
  Color corners[4] = {from, vertical ? from : to, to, vertical ? to : from};
  quad(r, r.center(), from, shape, params, {0, 0, 0, 0}, corners);
}

void Painter::stroke(const Rect& r, float radius, float width, Color top, Color bottom) {
  radius = std::min(radius, std::min(r.w, r.h) * 0.5f);
  float shape[4] = {r.w * 0.5f, r.h * 0.5f, radius, width};
  float params[4] = {1, 0, 0, 0};
  Color corners[4] = {top, top, bottom, bottom};
  quad(r.inset(-1), r.center(), top, shape, params, {0, 0, 0, 0}, corners);
}

void Painter::gradient(const Rect& r, const Color corners[4]) {
  float shape[4] = {r.w * 0.5f + 2, r.h * 0.5f + 2, 0, 0};
  float params[4] = {0, 0, 0, 0};
  quad(r, r.center(), corners[0], shape, params, {0, 0, 0, 0}, corners);
}

void Painter::stroke(const Rect& r, float radius, float width, Color c) {
  radius = std::min(radius, std::min(r.w, r.h) * 0.5f);
  float shape[4] = {r.w * 0.5f, r.h * 0.5f, radius, width};
  float params[4] = {1, 0, 0, 0};
  quad(r.inset(-1), r.center(), c, shape, params);
}

void Painter::shadow(const Rect& r, float radius, float blur, Color c) {
  float shape[4] = {r.w * 0.5f, r.h * 0.5f, std::min(radius + blur * 0.5f, std::min(r.w, r.h) * 0.5f), 0};
  float params[4] = {0, blur, 0, 0};
  quad(r.inset(-blur), r.center(), c, shape, params);
}

void Painter::line(Vec2 a, Vec2 b, float width, Color c) {
  float hw = width * 0.5f;
  Rect bounds{std::min(a.x, b.x) - hw - 1, std::min(a.y, b.y) - hw - 1, std::fabs(a.x - b.x) + width + 2,
              std::fabs(a.y - b.y) + width + 2};
  float shape[4] = {a.x, a.y, b.x, b.y};
  float params[4] = {5, 0, hw, 0};
  quad(bounds, {0, 0}, c, shape, params);
}

void Painter::triangle(Vec2 a, Vec2 b, Vec2 c, Color fill, float round) {
  float minx = std::min({a.x, b.x, c.x}) - round - 1, maxx = std::max({a.x, b.x, c.x}) + round + 1;
  float miny = std::min({a.y, b.y, c.y}) - round - 1, maxy = std::max({a.y, b.y, c.y}) + round + 1;
  float shape[4] = {a.x, a.y, b.x, b.y};
  float params[4] = {4, round + 1.0f, c.x, c.y};
  quad({minx, miny, maxx - minx, maxy - miny}, {0, 0}, fill, shape, params);
}

void Painter::arc(Vec2 center, float radius, float width, float angle, float aperture, Color c) {
  float e = radius + width;
  // Shader works with y up; flip the local y by flipping the angle.
  float shape[4] = {radius, width * 0.5f, -angle, aperture};
  float params[4] = {6, 0, 0, 0};
  quad({center.x - e, center.y - e, 2 * e, 2 * e}, center, c, shape, params);
}

void Painter::text(const ShapedText& t, Vec2 baseline, Color c) {
  if (textShadow_.a > 0.001f && c.a > 0.001f) {
    // A soft dark halo: the glyphs drawn faint around and under the text.
    Color saved = textShadow_;
    Color sh = textShadow_.withAlpha(c.a);
    Color s0 = sh.withAlpha(sh.a * 0.45f), s1 = sh.withAlpha(sh.a * 0.14f), s2 = sh.withAlpha(sh.a * 0.07f);
    float rr = std::max(1.5f, t.px * 0.08f);
    textShadow_ = Color{0, 0, 0, 0};
    text(t, {baseline.x, baseline.y + rr * 0.6f}, s0);
    for (int i = 0; i < 6; ++i) {
      float a = i * kPi / 3;
      text(t, {baseline.x + std::cos(a) * rr, baseline.y + rr * 0.5f + std::sin(a) * rr}, s1);
    }
    for (int i = 0; i < 8; ++i) {
      float a = (i + 0.5f) * kPi / 4;
      text(t, {baseline.x + std::cos(a) * rr * 2.4f, baseline.y + rr + std::sin(a) * rr * 2.4f}, s2);
    }
    textShadow_ = saved;
  }
  setImage(image_);  // glyphs use unit 0, no image change needed
  Vec2 off = offsets_.back();
  for (const ShapedGlyph& g : t.glyphs) {
    float gx = baseline.x + off.x + g.x;
    float fx = std::floor(gx);
    int sub = int((gx - fx) * 4.0f + 0.5f);
    if (sub == 4) { sub = 0; fx += 1; }
    const AtlasGlyph* ag = fonts_->glyph(t.weight, t.px, g.glyph, sub, g.face);
    if (!ag || ag->w == 0) continue;
    float x = fx + ag->left - off.x;
    float y = std::round(baseline.y + g.y) - ag->top;
    float shape[4] = {0, 0, 0, 0};
    float params[4] = {2, 0, 0, 0};
    quad({x, y, float(ag->w), float(ag->h)}, {0, 0}, c, shape, params,
         {ag->u0, ag->v0, ag->u1 - ag->u0, ag->v1 - ag->v0});
  }
}

void Painter::image(GLuint tex, const Rect& r, Color tint, float radius, Rect uv) {
  setImage(tex);
  float shape[4] = {r.w * 0.5f, r.h * 0.5f, radius, 0};
  float params[4] = {3, 0, 0, 0};
  quad(r, r.center(), tint, shape, params, uv);
}

void Painter::image(GLuint tex, const Rect& r, const Color corners[4], float radius, Rect uv, float grain) {
  setImage(tex);
  float shape[4] = {r.w * 0.5f, r.h * 0.5f, radius, 0};
  float params[4] = {3, 0, grain, 0};
  quad(r, r.center(), corners[0], shape, params, uv, corners);
}

void Painter::keepInside(const Rect& r, float radius) {
  flush();
  // Multiply what is there by the shape's coverage.
  glBlendFunc(GL_ZERO, GL_SRC_ALPHA);
  Rect all{-offsets_.back().x, -offsets_.back().y, float(w_), float(h_)};
  float shape[4] = {r.w * 0.5f, r.h * 0.5f, std::min(radius, std::min(r.w, r.h) * 0.5f), 0};
  float params[4] = {0, 0, 0, 0};
  std::vector<float> saved = opacity_;
  opacity_.assign(1, 1.0f);
  quad(all, r.center(), Color{1, 1, 1, 1}, shape, params);
  opacity_ = saved;
  flush();
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

void Painter::setImage(GLuint tex) {
  if (tex == image_) return;
  flush();
  image_ = tex;
}

void Painter::flush() {
  if (verts_.empty()) return;
  fonts_->uploadIfDirty();
  prog_.use();
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, fonts_->atlasTexture());
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, image_);
  glActiveTexture(GL_TEXTURE0);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  size_t bytes = verts_.size() * sizeof(Vertex);
  if (bytes > vboCapacity_) {
    vboCapacity_ = std::max(bytes, size_t(256 * 1024));
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vboCapacity_), nullptr, GL_STREAM_DRAW);
  } else {
    // Orphan, then fill: avoids waiting on draws still reading the buffer.
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vboCapacity_), nullptr, GL_STREAM_DRAW);
  }
  glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(bytes), verts_.data());
  glDrawArrays(GL_TRIANGLES, 0, GLsizei(verts_.size()));
  glBindVertexArray(0);
  verts_.clear();
}

void Painter::pushClip(const Rect& r0) {
  flush();
  Vec2 off = offsets_.back();
  Rect r = r0.offset(off.x, off.y);
  {
    // Inside the surface, and inside the clip around it.
    const Rect p = clips_.empty() ? Rect{0, 0, float(w_), float(h_)} : clips_.back();
    float x0 = std::max(r.x, p.x), y0 = std::max(r.y, p.y);
    float x1 = std::min(r.right(), p.right()), y1 = std::min(r.bottom(), p.bottom());
    r = {x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0)};
  }
  clips_.push_back(r);
  glEnable(GL_SCISSOR_TEST);
  glScissor(int(r.x), int(h_ - r.bottom()), int(std::ceil(r.w)), int(std::ceil(r.h)));
}

void Painter::popClip() {
  flush();
  clips_.pop_back();
  if (clips_.empty()) {
    glDisable(GL_SCISSOR_TEST);
  } else {
    const Rect& r = clips_.back();
    glScissor(int(r.x), int(h_ - r.bottom()), int(std::ceil(r.w)), int(std::ceil(r.h)));
  }
}

void Painter::pushOpacity(float a) { opacity_.push_back(opacity_.back() * a); }
void Painter::popOpacity() { opacity_.pop_back(); }
void Painter::pushOffset(Vec2 d) { offsets_.push_back(offsets_.back() + d); }
void Painter::popOffset() { offsets_.pop_back(); }

}  // namespace mt
