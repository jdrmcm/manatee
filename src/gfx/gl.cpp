#include "gfx/gl.h"

#include <cstring>

#include "core/log.h"

#define MT_GL_DEFINE(type, name) type mt_##name = nullptr;
MT_GL_FUNCS(MT_GL_DEFINE)
#undef MT_GL_DEFINE

namespace mt::gl {

static bool g_gles = false;

bool load(GetProcAddress getProc) {
  bool ok = true;
#define MT_GL_LOAD(type, name)                                \
  mt_##name = reinterpret_cast<type>(getProc(#name));         \
  if (!mt_##name) {                                           \
    LOGE("missing GL entry point %s", #name);                 \
    ok = false;                                               \
  }
  MT_GL_FUNCS(MT_GL_LOAD)
#undef MT_GL_LOAD
  if (!ok) return false;
  const char* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
  g_gles = ver && std::strstr(ver, "OpenGL ES") != nullptr;
  LOGI("GL %s, %s", ver ? ver : "?",
       reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
  return true;
}

bool isGLES() { return g_gles; }

void enableSrgbWrite(bool on) {
  if (g_gles) return;
  if (on)
    glEnable(GL_FRAMEBUFFER_SRGB);
  else
    glDisable(GL_FRAMEBUFFER_SRGB);
}

void checkError(const char* where) {
  for (GLenum e = glGetError(); e != GL_NO_ERROR; e = glGetError()) LOGW("GL error 0x%x at %s", e, where);
}

}  // namespace mt::gl
