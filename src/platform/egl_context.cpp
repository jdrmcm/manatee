#include "platform/egl_context.h"

#include <EGL/eglext.h>

#include <cstring>
#include <vector>

#include "core/log.h"

namespace mt {

void* EglContext::getProc(const char* name) { return reinterpret_cast<void*>(eglGetProcAddress(name)); }

static EGLDisplay openDisplay() {
  const char* clientExts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
  auto has = [&](const char* e) { return clientExts && std::strstr(clientExts, e); };
  auto getPlatformDisplay =
      reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
  // A GPU device without any window system: works on NVIDIA and Mesa.
  if (getPlatformDisplay && has("EGL_EXT_platform_device")) {
    auto queryDevices = reinterpret_cast<PFNEGLQUERYDEVICESEXTPROC>(eglGetProcAddress("eglQueryDevicesEXT"));
    EGLDeviceEXT devices[8];
    EGLint count = 0;
    if (queryDevices && queryDevices(8, devices, &count) && count > 0) {
      for (EGLint i = 0; i < count; ++i) {
        EGLDisplay d = getPlatformDisplay(EGL_PLATFORM_DEVICE_EXT, devices[i], nullptr);
        if (d != EGL_NO_DISPLAY && eglInitialize(d, nullptr, nullptr)) {
          const char* exts = eglQueryString(d, EGL_EXTENSIONS);
          if (exts && std::strstr(exts, "EGL_KHR_surfaceless_context")) return d;
          eglTerminate(d);
        }
      }
    }
  }
  if (getPlatformDisplay && has("EGL_MESA_platform_surfaceless")) {
    EGLDisplay d = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    if (d != EGL_NO_DISPLAY && eglInitialize(d, nullptr, nullptr)) return d;
  }
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (d != EGL_NO_DISPLAY && eglInitialize(d, nullptr, nullptr)) return d;
  return EGL_NO_DISPLAY;
}

bool EglContext::create(bool wantGles) {
  gles = wantGles;
  display = openDisplay();
  if (display == EGL_NO_DISPLAY) {
    LOGE("no EGL display");
    return false;
  }
  if (!eglBindAPI(gles ? EGL_OPENGL_ES_API : EGL_OPENGL_API)) {
    LOGE("eglBindAPI failed");
    return false;
  }
  const EGLint cfgAttribs[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                               EGL_RENDERABLE_TYPE, gles ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_BIT,
                               EGL_SURFACE_TYPE, 0, EGL_NONE};
  EGLint n = 0;
  if (!eglChooseConfig(display, cfgAttribs, &config, 1, &n) || n == 0) {
    LOGE("no EGL config");
    return false;
  }
  struct Version { int major, minor; };
  const Version esVersions[] = {{3, 2}, {3, 1}, {3, 0}};
  const Version glVersions[] = {{4, 6}, {4, 5}, {4, 3}, {3, 3}};
  const Version* list = gles ? esVersions : glVersions;
  int count = gles ? 3 : 4;
  for (int i = 0; i < count && context == EGL_NO_CONTEXT; ++i) {
    std::vector<EGLint> attribs = {EGL_CONTEXT_MAJOR_VERSION, list[i].major, EGL_CONTEXT_MINOR_VERSION,
                                   list[i].minor};
    if (!gles) attribs.insert(attribs.end(), {EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT});
    attribs.push_back(EGL_NONE);
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, attribs.data());
  }
  if (context == EGL_NO_CONTEXT) {
    LOGE("eglCreateContext failed");
    return false;
  }
  return makeCurrent();
}

bool EglContext::makeCurrent() {
  if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) {
    LOGE("eglMakeCurrent failed: 0x%x", eglGetError());
    return false;
  }
  return true;
}

void EglContext::destroy() {
  if (display == EGL_NO_DISPLAY) return;
  eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
  eglTerminate(display);
  display = EGL_NO_DISPLAY;
  context = EGL_NO_CONTEXT;
}

}  // namespace mt
