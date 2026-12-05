// The graphics API side of an OpenXR session, behind a small interface so a
// Vulkan binding can replace the EGL one if the device needs it.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "platform/xr/xr_includes.h"

namespace mt {

class XrGraphicsBinding {
 public:
  virtual ~XrGraphicsBinding() = default;
  // Instance extensions this binding needs.
  virtual std::vector<std::string> requiredExtensions() const = 0;
  // Checks the runtime's requirements and creates the context (made current).
  virtual bool init(XrInstance instance, XrSystemId system) = 0;
  // Struct to chain into XrSessionCreateInfo::next.
  virtual const void* sessionBinding() const = 0;
  // Picks a swapchain format from the runtime's list. 0 if none fits.
  virtual int64_t chooseColorFormat(const std::vector<int64_t>& formats) const = 0;
  virtual std::vector<GLuint> swapchainImages(XrSwapchain swapchain) const = 0;
  virtual void* (*procLoader() const)(const char*) = 0;
  virtual void shutdown() = 0;
};

// EGL context bound through XR_MNDX_egl_enable, GL core or GLES 3.
std::unique_ptr<XrGraphicsBinding> makeEglBinding(bool gles);

}  // namespace mt
