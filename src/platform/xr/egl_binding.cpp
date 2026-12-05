#include <cstring>

#include "core/log.h"
#include "platform/egl_context.h"
#include "platform/xr/graphics_binding.h"

namespace mt {

namespace {

class EglBinding : public XrGraphicsBinding {
 public:
  explicit EglBinding(bool gles) : gles_(gles) {}

  std::vector<std::string> requiredExtensions() const override {
    return {"XR_MNDX_egl_enable", gles_ ? XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME : XR_KHR_OPENGL_ENABLE_EXTENSION_NAME};
  }

  bool init(XrInstance instance, XrSystemId system) override {
    // The spec requires asking for the graphics requirements before
    // creating a session.
    if (gles_) {
      PFN_xrGetOpenGLESGraphicsRequirementsKHR fn = nullptr;
      xrGetInstanceProcAddr(instance, "xrGetOpenGLESGraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&fn));
      XrGraphicsRequirementsOpenGLESKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
      if (!fn || XR_FAILED(fn(instance, system, &req))) {
        LOGE("xrGetOpenGLESGraphicsRequirementsKHR failed");
        return false;
      }
      LOGI("runtime wants GLES %d.%d .. %d.%d", XR_VERSION_MAJOR(req.minApiVersionSupported),
           XR_VERSION_MINOR(req.minApiVersionSupported), XR_VERSION_MAJOR(req.maxApiVersionSupported),
           XR_VERSION_MINOR(req.maxApiVersionSupported));
    } else {
      PFN_xrGetOpenGLGraphicsRequirementsKHR fn = nullptr;
      xrGetInstanceProcAddr(instance, "xrGetOpenGLGraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&fn));
      XrGraphicsRequirementsOpenGLKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR};
      if (!fn || XR_FAILED(fn(instance, system, &req))) {
        LOGE("xrGetOpenGLGraphicsRequirementsKHR failed");
        return false;
      }
      LOGI("runtime wants GL %d.%d .. %d.%d", XR_VERSION_MAJOR(req.minApiVersionSupported),
           XR_VERSION_MINOR(req.minApiVersionSupported), XR_VERSION_MAJOR(req.maxApiVersionSupported),
           XR_VERSION_MINOR(req.maxApiVersionSupported));
    }
    if (!egl_.create(gles_)) return false;
    binding_.type = XR_TYPE_GRAPHICS_BINDING_EGL_MNDX;
    binding_.next = nullptr;
    binding_.getProcAddress = reinterpret_cast<PFN_xrEglGetProcAddressMNDX>(eglGetProcAddress);
    binding_.display = egl_.display;
    binding_.config = egl_.config;
    binding_.context = egl_.context;
    return true;
  }

  const void* sessionBinding() const override { return &binding_; }

  int64_t chooseColorFormat(const std::vector<int64_t>& formats) const override {
    // sRGB first: the app writes linear light and the GPU encodes.
    for (int64_t want : {int64_t(GL_SRGB8_ALPHA8)})
      for (int64_t f : formats)
        if (f == want) return f;
    return 0;
  }

  std::vector<GLuint> swapchainImages(XrSwapchain sc) const override {
    uint32_t n = 0;
    xrEnumerateSwapchainImages(sc, 0, &n, nullptr);
    std::vector<GLuint> out;
    if (gles_) {
      std::vector<XrSwapchainImageOpenGLESKHR> imgs(n, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
      xrEnumerateSwapchainImages(sc, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(imgs.data()));
      for (auto& i : imgs) out.push_back(i.image);
    } else {
      std::vector<XrSwapchainImageOpenGLKHR> imgs(n, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR});
      xrEnumerateSwapchainImages(sc, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(imgs.data()));
      for (auto& i : imgs) out.push_back(i.image);
    }
    return out;
  }

  void* (*procLoader() const)(const char*) override { return EglContext::getProc; }

  void shutdown() override { egl_.destroy(); }

 private:
  bool gles_;
  EglContext egl_;
  XrGraphicsBindingEGLMNDX binding_{};
};

}  // namespace

std::unique_ptr<XrGraphicsBinding> makeEglBinding(bool gles) { return std::make_unique<EglBinding>(gles); }

}  // namespace mt
