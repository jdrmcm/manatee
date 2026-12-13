#!/bin/sh
# Builds manatee for Linux aarch64 (the Steam Frame) in a Debian 13
# container: the cross compiler and arm64 libraries come from Debian, so the
# host needs only Docker. Output:
#   build-aarch64/            the build tree
#   dist-aarch64/bin/manatee  the program
#   dist-aarch64/share/       fonts
#   dist-aarch64/lib/         the libraries it needs beyond glibc and the
#                             graphics driver (with BUNDLE=1), libavcodec
#                             rebuilt with patches/ffmpeg (V4L2 decoding)
#                             and libmanatee_q10c (10-bit decoding)
#   dist-aarch64/lib/libdns_sd.so.1  the app's own stand-in for Avahi's
#                             libdns_sd (src/media/dnssd_shim.c): UxPlay
#                             registers AirPlay through it and the app
#                             announces it, as SteamOS's avahi-daemon
#                             does not publish
#   dist-aarch64/manatee.sh   runs it with those libraries
#   dist-aarch64/libexec/uxplay  UxPlay, the AirPlay receiver (GPL-3, run
#                             as a separate program), built from its
#                             release; with BUNDLE=1 its libraries and the
#                             GStreamer plugins it uses go to lib/ and
#                             lib/gstreamer-1.0/
#   dist-aarch64/share/manatee/licenses/  the licences of all of the above;
#                             with BUNDLE=1 also FFmpeg's and, under debian/,
#                             the copyright file of each Debian package the
#                             libraries come from (debian/packages.txt)
# YOUTUBE=0 builds without the YouTube features (-DMANATEE_YOUTUBE=OFF) and
# strips the program: the Steam build. The default, YOUTUBE=1, keeps them.
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
docker build -q -t manatee-aarch64 "$here/tools/aarch64" >/dev/null
docker run --rm --user "$(id -u):$(id -g)" -e BUNDLE="${BUNDLE:-0}" -e YOUTUBE="${YOUTUBE:-1}" -v "$here:/src" -w /src manatee-aarch64 sh -c '
  set -e
  cmake -S . -B build-aarch64 -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=/opt/aarch64-toolchain.cmake \
    -DMANATEE_DESKTOP=OFF -DMANATEE_TESTS=OFF -DMANATEE_Q10C=ON -DMANATEE_OVERLAY=ON \
    -DMANATEE_YOUTUBE=$([ "$YOUTUBE" = 0 ] && echo OFF || echo ON) >/dev/null
  ninja -C build-aarch64
  rm -rf dist-aarch64 && mkdir -p dist-aarch64/bin dist-aarch64/share/manatee dist-aarch64/lib
  if [ "$YOUTUBE" = 0 ]; then
    aarch64-linux-gnu-strip -o dist-aarch64/bin/manatee build-aarch64/manatee
  else
    cp -p build-aarch64/manatee dist-aarch64/bin/
  fi
  cp -rp assets/. dist-aarch64/share/manatee/
  mkdir -p dist-aarch64/share/manatee/licenses
  cp -p LICENSE NOTICE src/video/q10c/LICENSE-APACHE dist-aarch64/share/manatee/licenses/
  cp -p third_party/openvr/LICENSE dist-aarch64/share/manatee/licenses/LICENSE-OPENVR
  # UxPlay from its release, unchanged (NOTICE says where its source is).
  uxv=1.73.7
  uxsum=65feb8732de666a7161a9e562aa603a7f5fe0ebb890c2a30c5e1a9c85c76309f
  ux=build-aarch64/uxplay-$uxv
  if [ ! -f "$ux/build/uxplay" ]; then
    rm -rf "$ux" && mkdir -p "$ux"
    curl -sSfL -o "$ux.tar.gz" "https://github.com/FDH2/UxPlay/archive/refs/tags/v$uxv.tar.gz"
    echo "$uxsum  $ux.tar.gz" | sha256sum -c --quiet
    tar -xzf "$ux.tar.gz" -C "$ux" --strip-components=1
    # UxPlay finds OpenSSL and others with find_library: look in the Debian
    # multiarch folders too.
    printf "%s\n" "include(/opt/aarch64-toolchain.cmake)" "set(CMAKE_FIND_ROOT_PATH / /usr/aarch64-linux-gnu)" \
      "set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)" >"$ux/toolchain.cmake"
    (cmake -S "$ux" -B "$ux/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE="$PWD/$ux/toolchain.cmake" -DNO_X11_DEPS=ON \
      -DDBUS_LIBRARY=/usr/lib/aarch64-linux-gnu/libdbus-1.so.3 &&
      ninja -C "$ux/build") >"$ux.log" 2>&1 || { tail -20 "$ux.log"; exit 1; }
  fi
  mkdir -p dist-aarch64/libexec
  aarch64-linux-gnu-strip -o dist-aarch64/libexec/uxplay "$ux/build/uxplay"
  cp -p "$ux/LICENSE" dist-aarch64/share/manatee/licenses/LICENSE-UXPLAY
  cp -p "$ux/lib/llhttp/LICENSE-MIT" dist-aarch64/share/manatee/licenses/LICENSE-UXPLAY-LLHTTP
  # The libdns_sd for UxPlay: ours, in place of the one from Avahi. With
  # BUNDLE=1 the walk below then skips it, so no libavahi-* comes along.
  aarch64-linux-gnu-strip --strip-unneeded -o dist-aarch64/lib/libdns_sd.so.1 build-aarch64/libdns_sd.so.1
  cat > dist-aarch64/manatee.sh <<"SH"
#!/bin/sh
here=$(cd "$(dirname "$0")" && pwd)
LD_LIBRARY_PATH="$here/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" exec "$here/bin/manatee" "$@"
SH
  chmod +x dist-aarch64/manatee.sh
  if [ "$BUNDLE" = 1 ]; then
    # Every library the program needs, found by walking DT_NEEDED, except
    # glibc and the graphics driver stack, which must come from the device.
    # The driver also loads Wayland, X11/xcb, expat, zlib and friends; an
    # older second copy of those on LD_LIBRARY_PATH breaks it (SteamOS Mesa
    # needs wl_fixes_interface, which Debian 13 libwayland-client lacks).
    skip="^(libc|libm|libdl|librt|libpthread|libresolv|ld-linux-aarch64|libEGL|libGL|libGLX|libGLdispatch|libGLESv2|libgbm|libdrm|libvulkan|libva|libva-drm|libva-x11|libva-wayland|libvdpau|libstdc\+\+|libgcc_s|libwayland-[a-z]*|libX11|libX11-xcb|libXau|libXdmcp|libXext|libXxf86vm|libxcb|libxcb-[a-z0-9]*|libxshmfence|libexpat|libffi|libz|libzstd|libdbus-1|libsystemd|libudev|libcap|libsensors)\.so"
    # The GStreamer plugins UxPlay uses with -vrtp and -artp (and the ones
    # it checks for at start), from Debian, never those on the headset.
    gst=/usr/lib/aarch64-linux-gnu/gstreamer-1.0
    mkdir -p dist-aarch64/lib/gstreamer-1.0
    for p in coreelements app audioconvert audioresample volume playback autodetect rtp udp videoparsersbad libav; do
      aarch64-linux-gnu-strip --strip-unneeded -o "dist-aarch64/lib/gstreamer-1.0/libgst$p.so" "$gst/libgst$p.so"
    done
    : >build-aarch64/bundled.txt
    for f in dist-aarch64/lib/gstreamer-1.0/*.so; do echo "$gst/$(basename "$f")" >>build-aarch64/bundled.txt; done
    todo="dist-aarch64/bin/manatee dist-aarch64/libexec/uxplay $(ls dist-aarch64/lib/gstreamer-1.0/*.so)"
    while [ -n "$todo" ]; do
      next=""
      for f in $todo; do
        for n in $(aarch64-linux-gnu-readelf -d "$f" | sed -n "s/.*NEEDED.*\[\(.*\)\]/\1/p"); do
          echo "$n" | grep -Eq "$skip" && continue
          [ -e "dist-aarch64/lib/$n" ] && continue
          p=$(ls /usr/lib/aarch64-linux-gnu/$n /lib/aarch64-linux-gnu/$n /usr/lib/aarch64-linux-gnu/*/$n 2>/dev/null | head -1)
          [ -n "$p" ] || { echo "not found: $n"; continue; }
          cp -pL "$p" "dist-aarch64/lib/$n"
          echo "$p" | sed "s|^/lib/|/usr/lib/|" >>build-aarch64/bundled.txt
          next="$next dist-aarch64/lib/$n"
        done
      done
      todo=$next
    done
    # libavcodec from the FFmpeg release Debian ships, with the V4L2
    # decoder fixes in patches/ffmpeg, replaces the Debian copy. Built once
    # per release and patch set.
    ver=$(dpkg-query -W -f="\${source:Upstream-Version}" libavcodec-dev:arm64)
    sum=$(cat patches/ffmpeg/*.patch | md5sum | cut -c1-8)
    ff=build-aarch64/ffmpeg-$ver
    if [ ! -f "$ff/.built-$sum" ]; then
      rm -rf "$ff" && mkdir -p build-aarch64
      curl -sSfL "https://ffmpeg.org/releases/ffmpeg-$ver.tar.xz" | tar -xJ -C build-aarch64
      for p in patches/ffmpeg/*.patch; do patch -d "$ff" -p1 -s < "$p"; done
      (cd "$ff" && PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig ./configure --enable-cross-compile --arch=aarch64 --target-os=linux \
        --cross-prefix=aarch64-linux-gnu- --pkg-config=pkg-config --prefix=/usr \
        --enable-shared --disable-static --disable-programs --disable-doc \
        --disable-avformat --disable-avdevice --disable-avfilter --disable-swscale \
        --disable-swresample --enable-gpl --enable-libdav1d --enable-v4l2-m2m &&
        make -j"$(nproc)" libavcodec/libavcodec.so.61) >"$ff.log" 2>&1 || { tail -20 "$ff.log"; exit 1; }
      touch "$ff/.built-$sum"
    fi
    aarch64-linux-gnu-strip --strip-unneeded -o dist-aarch64/lib/libavcodec.so.61 "$ff/libavcodec/libavcodec.so.61"
    cp -p "$ff/COPYING.GPLv2" dist-aarch64/share/manatee/licenses/COPYING-FFMPEG-GPLv2
    cp -p "$ff/LICENSE.md" dist-aarch64/share/manatee/licenses/LICENSE-FFMPEG.md
    # The Debian packages the other libraries come from, with versions and
    # source package names (their source is on sources.debian.org), and
    # each one'"'"'s copyright file.
    lic=dist-aarch64/share/manatee/licenses/debian
    mkdir -p "$lic"
    pkgs=$(dpkg -S $(sort -u build-aarch64/bundled.txt) 2>/dev/null | cut -d: -f1,2 | tr -d " " | tr "," "\n" | sort -u)
    dpkg-query -W -f="\${binary:Package} \${Version} source: \${source:Package}\n" $pkgs >"$lic/packages.txt"
    for p in $pkgs; do
      d=/usr/share/doc/${p%%:*}/copyright
      [ -f "$d" ] && cp -pL "$d" "$lic/${p%%:*}.copyright"
    done
    # The 10-bit converter libavcodec loads (it uses the device Vulkan).
    aarch64-linux-gnu-strip --strip-unneeded -o dist-aarch64/lib/libmanatee_q10c.so build-aarch64/libmanatee_q10c.so
    echo "libavcodec: FFmpeg $ver with $(ls patches/ffmpeg | wc -l) patches"
  fi
  file dist-aarch64/bin/manatee
  file dist-aarch64/libexec/uxplay
  echo "libraries bundled: $(ls dist-aarch64/lib | wc -l), $(du -sh dist-aarch64 | cut -f1) in all"'
