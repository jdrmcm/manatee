#include "gfx/backdrop_pass.h"

#include <algorithm>
#include <cmath>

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

// Row 0 of the texture is the panel's top, as the painter samples images.
const char* kFS = R"(
in vec2 v_uv;
uniform mat4 u_model;
uniform vec3 u_size;      // width, height, radius (0: flat)
uniform vec3 u_eye;
uniform mat3 u_toPano;
uniform sampler2D u_pano;
uniform float u_level;
uniform float u_pass;
uniform float u_lod;
uniform float u_spread;   // blur radius, radians
uniform int u_occ;
uniform mat4 u_occInv;
uniform vec2 u_occHalf;
out vec4 o_color;
const float PI = 3.14159265;

vec3 pano(vec3 dir) {
  vec3 d = normalize(u_toPano * dir);
  float u = 0.5 + atan(d.x, -d.z) / (2.0 * PI);
  float v = 0.5 - asin(clamp(d.y, -1.0, 1.0)) / PI;
  return textureLod(u_pano, vec2(u, v), u_lod).rgb;
}

void main() {
  float x = (v_uv.x - 0.5) * u_size.x;
  float y = (0.5 - v_uv.y) * u_size.y;
  vec3 local = vec3(x, y, 0.0);
  if (u_size.z > 0.0) {
    float th = x / u_size.z;
    local = vec3(u_size.z * sin(th), y, -u_size.z * cos(th));
  }
  vec3 p = (u_model * vec4(local, 1.0)).xyz;
  vec3 dir = normalize(p - u_eye);

  vec3 c = vec3(0.0);
  if (u_level > 0.0) {
    // Taps on a spiral round the direction: a wide, smooth blur.
    vec3 up = abs(dir.y) < 0.95 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 t1 = normalize(cross(dir, up));
    vec3 t2 = cross(t1, dir);
    const int N = 24;
    float wsum = 0.0;
    for (int i = 0; i < N; ++i) {
      float f = (float(i) + 0.5) / float(N);
      float r = sqrt(f) * u_spread;
      float a = float(i) * 2.39996;
      float w = 1.0 - 0.6 * f;
      c += pano(dir + (t1 * cos(a) + t2 * sin(a)) * r) * w;
      wsum += w;
    }
    c = c / wsum * u_level;
  }
  // Darker and a little richer than the world, as tinted glass: bright
  // skies come down most, so white text on it keeps its contrast.
  float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
  c = max(mix(vec3(l), c, 1.3), 0.0);
  c *= 0.17 / (l + 0.17);
  c = mix(c, vec3(0.06), u_pass);
  if (u_occ == 1) {
    // The screen behind: a dark smoke where the ray meets it.
    vec3 o = (u_occInv * vec4(p, 1.0)).xyz;
    vec3 od = mat3(u_occInv) * dir;
    if (abs(od.z) > 1e-4) {
      float t = -o.z / od.z;
      vec2 q = (o + od * t).xy;
      if (t > 0.0 && abs(q.x) <= u_occHalf.x && abs(q.y) <= u_occHalf.y) c = vec3(0.004, 0.005, 0.007);
    }
  }
  o_color = vec4(c, 1.0);
}
)";

}  // namespace

bool BackdropPass::init() {
  if (!prog_.build("backdrop", kVS, kFS, "")) return false;
  prog_.use();
  glUniform1i(prog_.loc("u_pano"), 0);
  glGenVertexArrays(1, &vao_);
  return true;
}

unsigned BackdropPass::render(const void* key, int w, int h, const BehindView& v) {
  RenderTarget& t = targets_[key];
  if (!t.valid() || t.width() != w || t.height() != h) {
    t.destroy();
    if (!t.create(w, h, GL_SRGB8_ALPHA8)) return 0;
  }
  t.bind();
  gl::enableSrgbWrite(true);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_SCISSOR_TEST);
  prog_.use();
  Mat4 model = Mat4::fromPose(v.pose);
  glUniformMatrix4fv(prog_.loc("u_model"), 1, GL_FALSE, model.m);
  glUniform3f(prog_.loc("u_size"), v.width, v.height, v.radius);
  glUniform3f(prog_.loc("u_eye"), v.eye.x, v.eye.y, v.eye.z);
  Mat4 r = Mat4::fromPose({{}, v.toPano});
  float m3[9] = {r.m[0], r.m[1], r.m[2], r.m[4], r.m[5], r.m[6], r.m[8], r.m[9], r.m[10]};
  glUniformMatrix3fv(prog_.loc("u_toPano"), 1, GL_FALSE, m3);
  bool pano = v.panorama && v.level > 0.001f;
  glUniform1f(prog_.loc("u_level"), pano ? v.level : 0.f);
  glUniform1f(prog_.loc("u_pass"), v.passthrough);
  // Blur about 7 degrees across, from a mip level a few taps cover.
  float spread = 0.12f;
  float lod = 0;
  if (pano) lod = std::max(0.f, std::log2(std::max(1, v.panoramaWidth) * spread / (4 * 2 * kPi)));
  glUniform1f(prog_.loc("u_lod"), lod);
  glUniform1f(prog_.loc("u_spread"), spread);
  glUniform1i(prog_.loc("u_occ"), v.occluder ? 1 : 0);
  if (v.occluder) {
    Mat4 inv = Mat4::fromPose(v.occluderPose.inverse());
    glUniformMatrix4fv(prog_.loc("u_occInv"), 1, GL_FALSE, inv.m);
    glUniform2f(prog_.loc("u_occHalf"), v.occluderWidth * 0.5f, v.occluderHeight * 0.5f);
  }
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, pano ? v.panorama : 0);
  glBindVertexArray(vao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  gl::enableSrgbWrite(false);
  return t.texture();
}

void BackdropPass::forget(const void* key) { targets_.erase(key); }

}  // namespace mt
