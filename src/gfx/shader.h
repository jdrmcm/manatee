// Shader programs, textures and render targets.
#pragma once

#include <string>

#include "core/math.h"
#include "gfx/gl.h"

namespace mt {

class Program {
 public:
  Program() = default;
  Program(const Program&) = delete;
  Program& operator=(const Program&) = delete;
  ~Program();

  // Sources omit the #version line; the right one for GL or GLES is added.
  // Attribute locations bind in the order given in `attribs` (comma separated).
  bool build(const char* name, const char* vs, const char* fs, const char* attribs);
  void use() const { glUseProgram(id_); }
  GLint loc(const char* uniform) const { return glGetUniformLocation(id_, uniform); }
  GLuint id() const { return id_; }

 private:
  GLuint id_ = 0;
};

// A texture we own, or a borrowed one (swapchain image).
struct Texture {
  GLuint id = 0;
  int width = 0, height = 0;
  bool owned = false;

  void create(int w, int h, GLenum internalFormat, bool linearFilter = true);
  void destroy();
};

// Framebuffer around one color texture.
class RenderTarget {
 public:
  RenderTarget() = default;
  RenderTarget(const RenderTarget&) = delete;
  RenderTarget& operator=(const RenderTarget&) = delete;
  ~RenderTarget();

  bool create(int w, int h, GLenum internalFormat);     // owns its texture
  bool wrap(GLuint texture, int w, int h);              // borrows a texture
  void destroy();
  void bind() const;  // binds and sets the viewport

  GLuint fbo() const { return fbo_; }
  GLuint texture() const { return tex_.id; }
  int width() const { return tex_.width; }
  int height() const { return tex_.height; }
  bool valid() const { return fbo_ != 0; }

 private:
  GLuint fbo_ = 0;
  Texture tex_;
};

}  // namespace mt
