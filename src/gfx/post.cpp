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
const char* kLightFS = R"(
in vec2 v_uv;
uniform sampler2D u_src;
uniform float u_amount;
out vec4 o_color;
void main() {
  float x0 = v_uv.x < 0.5 ? 0.0 : 0.5;
  vec3 c = vec3(0.0);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      c += texture(u_src, vec2(x0 + (float(x) + 0.5) / 16.0, (float(y) + 0.5) / 8.0)).rgb;
  o_color = vec4(c / 64.0, u_amount);
}
)";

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

bool ScreenLight::init() {
  if (!prog_.build("screenlight", kVS, kLightFS, "")) return false;
  prog_.use();
  glUniform1i(prog_.loc("u_src"), 0);
  glGenVertexArrays(1, &vao_);
  // Linear 8 bit is coarse in the darks, sRGB keeps them.
  if (!rt_.create(kW, kH, GL_SRGB8_ALPHA8)) return false;
  rt_.bind();
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  return true;
}

void ScreenLight::destroy() { rt_.destroy(); }

void ScreenLight::accumulate(GLuint source, float amount) {
  if (!rt_.valid() || !source) return;
  rt_.bind();
  gl::enableSrgbWrite(true);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  prog_.use();
  glUniform1f(prog_.loc("u_amount"), clampf(amount, 0, 1));
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, source);
  glBindVertexArray(vao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  gl::enableSrgbWrite(false);
}

}  // namespace mt
