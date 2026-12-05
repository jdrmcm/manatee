// OpenXR headers with the EGL platform and both GL bindings enabled.
#pragma once

#include <EGL/egl.h>
#include <time.h>

#include "gfx/gl.h"

#define XR_USE_PLATFORM_EGL
#define XR_USE_GRAPHICS_API_OPENGL
#define XR_USE_GRAPHICS_API_OPENGL_ES
#define XR_USE_TIMESPEC
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
