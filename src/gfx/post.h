// Small passes over finished surfaces.
//
// TintPass scales a surface's color in linear light (brightness, the warm
// Night tint). It runs once when the surface changes, not every frame.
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

}  // namespace mt
