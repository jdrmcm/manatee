// Small passes over finished surfaces.
//
// TintPass scales a surface's color in linear light (brightness, the warm
// Night tint). It runs once when the surface changes, not every frame.
//
// ScreenLight keeps a tiny, slowly blended copy of what the screen shows,
// so the cinema room can be lit by the picture without reading it back.
#pragma once

#include "gfx/shader.h"

namespace mt {

class TintPass {
 public:
  bool init();
  // Multiplies the target's color by `mul` (linear). Alpha is kept, which
  // is right for premultiplied surfaces too.
  void apply(const RenderTarget& target, Vec3 mul);

 private:
  Program prog_;
  GLuint vao_ = 0;
};

class ScreenLight {
 public:
  // Two texels: the left and right halves of the picture.
  static constexpr int kW = 2, kH = 1;
  bool init();
  void destroy();
  // Blends `source` into the light map; `amount` 0..1 is how far to move.
  void accumulate(GLuint source, float amount);
  GLuint texture() const { return rt_.texture(); }
  bool valid() const { return rt_.valid(); }

 private:
  Program prog_;
  GLuint vao_ = 0;
  RenderTarget rt_;
};

}  // namespace mt
