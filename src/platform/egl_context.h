// An EGL context with no window surface. Used for headless runs and as the
// graphics context handed to OpenXR (XR_MNDX_egl_enable).
#pragma once

#include <EGL/egl.h>

namespace mt {

struct EglContext {
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLConfig config = nullptr;
  EGLContext context = EGL_NO_CONTEXT;
  bool gles = true;

  // `gles`: GLES 3.x, otherwise desktop GL core. Makes the context current.
  bool create(bool gles);
  void destroy();
  bool makeCurrent();
  static void* getProc(const char* name);
};

}  // namespace mt
