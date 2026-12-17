# Cross-compiles manatee for Linux aarch64 (the Steam Frame) on an x86_64
# host: Debian's cross compiler plus arm64 development packages. gcc, make,
# curl and dav1d are for the patched libavcodec (see build-aarch64.sh); the
# Vulkan headers and glslang for libmanatee_q10c. libplist, OpenSSL, the
# Avahi dns_sd layer and GStreamer (with the plugins it bundles) are for
# UxPlay, the AirPlay receiver the app runs as a separate program.
FROM debian:trixie
RUN dpkg --add-architecture arm64 && apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      cmake ninja-build pkgconf crossbuild-essential-arm64 file \
      libmpv-dev:arm64 libavformat-dev:arm64 libavcodec-dev:arm64 libswscale-dev:arm64 libavutil-dev:arm64 \
      libopenxr-dev:arm64 libfreetype-dev:arm64 libharfbuzz-dev:arm64 \
      libegl-dev:arm64 libgles-dev:arm64 libpng-dev:arm64 libcurl4-openssl-dev:arm64 \
      libsqlite3-dev:arm64 libturbojpeg0-dev:arm64 libwebp-dev:arm64 zlib1g-dev:arm64 nlohmann-json3-dev \
      libdbus-1-dev:arm64 \
      gcc libc6-dev make patch curl ca-certificates xz-utils libdav1d-dev:arm64 \
      libvulkan-dev:arm64 glslang-tools \
      libplist-dev:arm64 libssl-dev:arm64 libavahi-compat-libdnssd-dev:arm64 \
      libgstreamer1.0-dev:arm64 libgstreamer-plugins-base1.0-dev:arm64 \
      gstreamer1.0-plugins-base:arm64 gstreamer1.0-plugins-good:arm64 \
      gstreamer1.0-plugins-bad:arm64 gstreamer1.0-libav:arm64 && \
    rm -rf /var/lib/apt/lists/*
COPY toolchain.cmake /opt/aarch64-toolchain.cmake
