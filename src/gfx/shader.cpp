#include "gfx/shader.h"

#include <cstring>
#include <sstream>
#include <vector>

#include "core/log.h"

namespace mt {

static const char* versionHeader() {
  return gl::isGLES() ? "#version 300 es\nprecision highp float;\nprecision highp int;\n"
                      : "#version 330 core\n";
}

static GLuint compile(const char* name, GLenum type, const char* src) {
  GLuint s = glCreateShader(type);
  const char* parts[] = {versionHeader(), src};
  glShaderSource(s, 2, parts, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    LOGE("shader %s (%s) failed:\n%s", name, type == GL_VERTEX_SHADER ? "vs" : "fs", log);
    glDeleteShader(s);
    return 0;
  }
  return s;
}

Program::~Program() {
  if (id_) glDeleteProgram(id_);
}

bool Program::build(const char* name, const char* vs, const char* fs, const char* attribs) {
  GLuint v = compile(name, GL_VERTEX_SHADER, vs);
  GLuint f = compile(name, GL_FRAGMENT_SHADER, fs);
  if (!v || !f) return false;
  id_ = glCreateProgram();
  glAttachShader(id_, v);
  glAttachShader(id_, f);
  std::stringstream ss(attribs);
  std::string a;
  GLuint index = 0;
  while (std::getline(ss, a, ',')) glBindAttribLocation(id_, index++, a.c_str());
  glLinkProgram(id_);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(id_, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetProgramInfoLog(id_, sizeof log, nullptr, log);
    LOGE("program %s link failed:\n%s", name, log);
    return false;
  }
  return true;
}

void Texture::create(int w, int h, GLenum internalFormat, bool linearFilter) {
  destroy();
  glGenTextures(1, &id);
  glBindTexture(GL_TEXTURE_2D, id);
  glTexStorage2D(GL_TEXTURE_2D, 1, internalFormat, w, h);
  GLint filter = linearFilter ? GL_LINEAR : GL_NEAREST;
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  width = w;
  height = h;
  owned = true;
}

void Texture::destroy() {
  if (owned && id) glDeleteTextures(1, &id);
  id = 0;
  width = height = 0;
  owned = false;
}

RenderTarget::~RenderTarget() { destroy(); }

static bool attach(GLuint& fbo, GLuint tex) {
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (st != GL_FRAMEBUFFER_COMPLETE) {
    LOGE("framebuffer incomplete: 0x%x", st);
    return false;
  }
  return true;
}

bool RenderTarget::create(int w, int h, GLenum internalFormat) {
  destroy();
  tex_.create(w, h, internalFormat);
  return attach(fbo_, tex_.id);
}

bool RenderTarget::wrap(GLuint texture, int w, int h) {
  destroy();
  tex_.id = texture;
  tex_.width = w;
  tex_.height = h;
  tex_.owned = false;
  return attach(fbo_, texture);
}

void RenderTarget::destroy() {
  if (fbo_) glDeleteFramebuffers(1, &fbo_);
  fbo_ = 0;
  tex_.destroy();
}

void RenderTarget::bind() const {
  glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
  glViewport(0, 0, tex_.width, tex_.height);
}

}  // namespace mt
