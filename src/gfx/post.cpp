#include "gfx/post.h"

namespace mt {

namespace {

const char* kVS = R"(
out vec2 v_uv;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  v_uv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char* kTintFS = R"(
uniform vec3 u_mul;
out vec4 o_color;
void main() { o_color = vec4(u_mul, 1.0); }
)";

// 64 taps spread over each half of the picture.

}  // namespace

bool TintPass::init() {
  if (!prog_.build("tint", kVS, kTintFS, "")) return false;
  glGenVertexArrays(1, &vao_);
  return true;
}

void TintPass::apply(const RenderTarget& target, Vec3 mul) {
  if (mul.x >= 0.999f && mul.y >= 0.999f && mul.z >= 0.999f) return;
  target.bind();
  gl::enableSrgbWrite(true);  // blend in linear light
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE);
  prog_.use();
  glUniform3f(prog_.loc("u_mul"), mul.x, mul.y, mul.z);
  glBindVertexArray(vao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  gl::enableSrgbWrite(false);
}

}  // namespace mt
