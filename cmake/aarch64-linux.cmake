# Cross build for the Steam Frame (Linux, aarch64).
#   cmake -S . -B build-arm64 -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/aarch64-linux.cmake -DMATINEE_SYSROOT=/path/to/sysroot
# The sysroot needs the aarch64 builds of mpv, FreeType, HarfBuzz, libpng,
# EGL/GLES, OpenXR loader and SDL3 (for the desktop and headless modes).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(MATINEE_SYSROOT "" CACHE PATH "aarch64 sysroot")
if(MATINEE_SYSROOT)
  set(CMAKE_SYSROOT ${MATINEE_SYSROOT})
  set(ENV{PKG_CONFIG_SYSROOT_DIR} ${MATINEE_SYSROOT})
  set(ENV{PKG_CONFIG_LIBDIR} "${MATINEE_SYSROOT}/usr/lib/pkgconfig:${MATINEE_SYSROOT}/usr/share/pkgconfig")
endif()

# Clang cross compiles without a separate toolchain install.
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
