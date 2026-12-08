// Immediate-mode 2D drawing into the bound render target: rounded rects,
// borders, soft shadows, text, images and a few shapes for icons. Shapes use
// signed distance fields, so edges stay smooth at any size. Pixel space,
// origin top-left, y down. Colors are sRGB with straight alpha; output is
// linear light with premultiplied alpha, for sRGB targets.
#pragma once

#include <cstdint>
#include <vector>

#include "core/math.h"
#include "gfx/font.h"
#include "gfx/shader.h"

namespace mt {

struct Color {
  float r = 0, g = 0, b = 0, a = 1;
  Color withAlpha(float alpha) const { return {r, g, b, a * alpha}; }
  static Color hex(uint32_t rgba) {
    return {((rgba >> 24) & 255) / 255.f, ((rgba >> 16) & 255) / 255.f,
            ((rgba >> 8) & 255) / 255.f, (rgba & 255) / 255.f};
  }
};
inline Color mix(Color a, Color b, float t) {
  return {lerpf(a.r, b.r, t), lerpf(a.g, b.g, t), lerpf(a.b, b.b, t), lerpf(a.a, b.a, t)};
}

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  float right() const { return x + w; }
  float bottom() const { return y + h; }
  Vec2 center() const { return {x + w * 0.5f, y + h * 0.5f}; }
  bool contains(Vec2 p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
  bool intersects(const Rect& o) const { return x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom(); }
  Rect inset(float d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
  Rect offset(float dx, float dy) const { return {x + dx, y + dy, w, h}; }
};

class Painter {
 public:
  bool init(FontSystem* fonts);
  FontSystem& fonts() { return *fonts_; }

  // Starts drawing into the currently bound target of size w x h.
  void begin(int w, int h);
  void end();

  void rect(const Rect& r, float radius, Color fill);
  // A rounded rect shaded from `top` to `bottom`.
  void rect(const Rect& r, float radius, Color top, Color bottom);
  void stroke(const Rect& r, float radius, float width, Color c);
  // A border shaded from `top` to `bottom` (a rim lit from above).
  void stroke(const Rect& r, float radius, float width, Color top, Color bottom);
  // Linear blend from `from` to `to`, top to bottom or left to right.
  void gradient(const Rect& r, Color from, Color to, bool vertical = true);
  // Bilinear blend of four corners: top left, top right, bottom right,
  // bottom left.
  void gradient(const Rect& r, const Color corners[4]);
  void shadow(const Rect& r, float radius, float blur, Color c);
  void circle(Vec2 c, float radius, Color fill) { rect({c.x - radius, c.y - radius, 2 * radius, 2 * radius}, radius, fill); }
  void line(Vec2 a, Vec2 b, float width, Color c);  // round caps
  void triangle(Vec2 a, Vec2 b, Vec2 c, Color fill, float round = 0);
  // Ring arc centered on `angle` (radians, 0 = right, counter-clockwise
  // with y up), spanning `aperture` on each side.
  void arc(Vec2 center, float radius, float width, float angle, float aperture, Color c);
  void text(const ShapedText& t, Vec2 baseline, Color c);
  // Textures hold straight alpha.
  void image(GLuint tex, const Rect& r, Color tint, float radius = 0, Rect uv = {0, 0, 1, 1});
  // The same with a tint per corner (TL, TR, BR, BL), for artwork that
  // fades out by its alpha, and `grain`: noise added in linear light.
  void image(GLuint tex, const Rect& r, const Color corners[4], float radius, Rect uv, float grain = 0);
  // Clears everything outside the rounded rect `r` to transparent.
  void keepInside(const Rect& r, float radius);
  // A soft shadow under all text drawn from here on (alpha 0: none).
  void setTextShadow(Color c) { textShadow_ = c; }
  Color textShadow() const { return textShadow_; }

  void pushClip(const Rect& r);
  void popClip();
  void pushOpacity(float a);
  void popOpacity();
  void pushOffset(Vec2 d);
  void popOffset();
  // Current clip in target pixels, or the whole target.
  Rect clip() const { return clips_.empty() ? Rect{0, 0, float(w_), float(h_)} : clips_.back(); }
  Vec2 offset() const { return offsets_.back(); }

 private:
  struct Vertex {
    float x, y, u, v;
    float r, g, b, a;
    float lx, ly;
    float s0, s1, s2, s3;
    float mode, soft, p2, p3;
  };
  // `corners` (TL, TR, BR, BL) overrides `c` per vertex when given.
  void quad(const Rect& bounds, Vec2 origin, Color c, const float shape[4], const float params[4],
            Rect uv = {0, 0, 0, 0}, const Color* corners = nullptr);
  void setImage(GLuint tex);
  void flush();
  Color applyOpacity(Color c) const;

  FontSystem* fonts_ = nullptr;
  Program prog_;
  GLint uProj_ = -1;
  GLuint vao_ = 0, vbo_ = 0;
  size_t vboCapacity_ = 0;
  std::vector<Vertex> verts_;
  GLuint image_ = 0;
  int w_ = 0, h_ = 0;
  std::vector<Rect> clips_;
  std::vector<float> opacity_{1.0f};
  std::vector<Vec2> offsets_{Vec2{0, 0}};
  Color textShadow_{0, 0, 0, 0};
};

}  // namespace mt
