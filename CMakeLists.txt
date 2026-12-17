cmake_minimum_required(VERSION 3.24)
project(manatee VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Editors look for compile_commands.json at the top of the tree.
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  file(CREATE_LINK ${CMAKE_BINARY_DIR}/compile_commands.json ${CMAKE_SOURCE_DIR}/compile_commands.json SYMBOLIC)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

option(MANATEE_DESKTOP "Build the desktop front end (SDL3 window)" ON)
option(MANATEE_XR "Build the OpenXR front end" ON)
# The SteamVR overlay front end (--overlay). Needs only the vendored OpenVR
# header: libopenvr_api.so is loaded at run time from SteamVR's own copy.
option(MANATEE_OVERLAY "Build the SteamVR overlay front end (OpenVR)" ON)
option(MANATEE_TESTS "Build unit tests" ON)
# OFF leaves out everything that talks to YouTube or runs yt-dlp: the
# YouTube tab and its pages, comments, sign-in, the Lounge cast target,
# InnerTube and the yt-dlp and Deno tools. Paste media URL then takes media
# files and HLS or DASH playlists only. The Steam build turns it off.
option(MANATEE_YOUTUBE "Build the YouTube features (InnerTube, yt-dlp, casting from the YouTube app)" ON)
option(MANATEE_Q10C "Build libmanatee_q10c, the Steam Frame's 10-bit decode helper (Vulkan)" OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
# The stills on the Files page (video/still_maker.cpp).
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libswscale libavutil)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(EGL REQUIRED IMPORTED_TARGET egl)
pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)

# Network, JSON, storage and image decoding for the library browser; zlib
# unpacks the Deno release (media/media_tools.cpp).
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(SQLITE REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(TURBOJPEG REQUIRED IMPORTED_TARGET libturbojpeg)
pkg_check_modules(WEBP REQUIRED IMPORTED_TARGET libwebp)
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
# Media keys and headphone buttons (media/mpris.cpp).
pkg_check_modules(DBUS REQUIRED IMPORTED_TARGET dbus-1)
find_package(nlohmann_json 3 REQUIRED)
find_package(Threads REQUIRED)

add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)

# Server, cache and data code: no GL, OpenXR or UI includes.
add_library(manatee_media STATIC
  src/core/config.cpp
  src/core/log.cpp
  src/core/paths.cpp
  src/core/process.cpp
  src/core/qr.cpp
  src/core/tasks.cpp
  src/net/http.cpp
  src/net/websocket.cpp
  src/media/model.cpp
  src/media/tracks.cpp
  src/media/item_facts.cpp
  src/media/jellyfin_api.cpp
  src/media/cache_store.cpp
  src/media/session.cpp
  src/media/jellyfin_repository.cpp
  src/media/image_loader.cpp
  src/media/playback_session.cpp
  src/media/volumes.cpp
  src/media/local_files.cpp
  src/media/offline_store.cpp
  src/media/sync.cpp
  src/media/downloads.cpp
  src/media/offline_repository.cpp
  src/media/library_repository.cpp
  src/media/seerr_api.cpp
  src/media/seerr.cpp
  src/media/server_address.cpp
  src/media/media_url.cpp
  src/media/jellyfin_remote.cpp
  src/media/airplay.cpp
  src/media/mdns.cpp
  src/media/mpris.cpp
  src/media/background.cpp
)
if(MANATEE_YOUTUBE)
  target_sources(manatee_media PRIVATE
    src/media/media_tools.cpp
    src/media/ytdlp.cpp
    src/media/innertube.cpp
    src/media/youtube_repository.cpp
    src/media/youtube_auth.cpp
    src/media/lounge.cpp)
endif()
target_include_directories(manatee_media PUBLIC src)
target_compile_definitions(manatee_media PUBLIC MANATEE_YOUTUBE=$<BOOL:${MANATEE_YOUTUBE}>)
target_compile_definitions(manatee_media PUBLIC MANATEE_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets")
target_link_libraries(manatee_media PUBLIC
  PkgConfig::CURL PkgConfig::SQLITE PkgConfig::TURBOJPEG PkgConfig::WEBP PkgConfig::PNG PkgConfig::ZLIB
  PkgConfig::DBUS nlohmann_json::nlohmann_json Threads::Threads)

add_library(manatee_core STATIC
  src/gfx/gl.cpp
  src/gfx/shader.cpp
  src/gfx/painter.cpp
  src/gfx/font.cpp
  src/gfx/scene_renderer.cpp
  src/gfx/post.cpp
  src/gfx/png_writer.cpp
  src/gfx/texture_cache.cpp
  src/gfx/panorama.cpp
  src/gfx/backdrop_pass.cpp
  src/ui/node.cpp
  src/ui/theme.cpp
  src/ui/style.cpp
  src/ui/text.cpp
  src/ui/widgets.cpp
  src/ui/collections.cpp
  src/ui/keyboard.cpp
  src/ui/focus.cpp
  src/ui/panel.cpp
  src/video/mpv_backend.cpp
  src/video/video_layout.cpp
  src/video/still_maker.cpp
  src/video/still_cache.cpp
  src/scene/screen.cpp
  src/scene/overlay_cards.cpp
  src/scene/tracking.cpp
  src/scene/anchor.cpp
  src/scene/side_panel.cpp
  src/scene/sphere_view.cpp
  src/scene/environments.cpp
  src/input/gestures.cpp
  src/input/tracking_sim.cpp
  src/app/app.cpp
  src/app/player_ui.cpp
  src/app/script.cpp
  src/app/panel_host.cpp
  src/browse/browser.cpp
  src/browse/cards.cpp
  src/browse/home_screen.cpp
  src/browse/library_screen.cpp
  src/browse/person_screen.cpp
  src/browse/detail_parts.cpp
  src/browse/settings_screen.cpp
  src/browse/track_choice.cpp
  src/browse/detail_screen.cpp
  src/browse/search_screen.cpp
  src/browse/signin_screen.cpp
  src/browse/downloads_screen.cpp
  src/browse/requests_screen.cpp
  src/browse/seerr_link_screen.cpp
  src/browse/server_screen.cpp
  src/browse/media_url_screen.cpp
  src/browse/licences_screen.cpp
  src/browse/start.cpp
  src/browse/files_screen.cpp
)
if(MANATEE_YOUTUBE)
  target_sources(manatee_core PRIVATE
    src/browse/youtube_look.cpp
    src/browse/youtube_screen.cpp
    src/browse/youtube_signin_screen.cpp
    src/browse/youtube_link_screen.cpp
    src/browse/youtube_feed_screen.cpp
    src/browse/youtube_search_screen.cpp
    src/browse/youtube_video_screen.cpp
    src/browse/youtube_channel_screen.cpp
    src/browse/youtube_comments.cpp
    src/browse/youtube_comments_screen.cpp)
endif()
target_include_directories(manatee_core PUBLIC src)

# The licence texts, built in so the Licences page always has them.
set(MANATEE_SOURCE_URL "https://github.com/jdrmcm/manatee" CACHE STRING
  "Where the source code is published (shown in Settings and on the Licences page)")
file(READ ${CMAKE_SOURCE_DIR}/LICENSE MANATEE_LICENSE_TEXT)
file(READ ${CMAKE_SOURCE_DIR}/NOTICE MANATEE_NOTICE_TEXT)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS LICENSE NOTICE)
configure_file(src/browse/licences_text.h.in ${CMAKE_BINARY_DIR}/generated/licences_text.h @ONLY)
target_include_directories(manatee_core PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(manatee_core PUBLIC
  MANATEE_VERSION="${PROJECT_VERSION}" MANATEE_SOURCE_URL="${MANATEE_SOURCE_URL}")

target_link_libraries(manatee_core PUBLIC
  manatee_media PkgConfig::MPV PkgConfig::FFMPEG PkgConfig::FREETYPE PkgConfig::HARFBUZZ PkgConfig::EGL PkgConfig::PNG
  ${CMAKE_DL_LIBS})

# libdns_sd.so.1 for the headset bundle: UxPlay registers its services
# through it, and the app announces them (media/dnssd_shim.h, media/mdns.h).
add_library(manatee_dns_sd SHARED src/media/dnssd_shim.c)
set_target_properties(manatee_dns_sd PROPERTIES OUTPUT_NAME dns_sd SOVERSION 1 C_VISIBILITY_PRESET hidden)

set(MANATEE_SOURCES src/main.cpp src/platform/egl_context.cpp)
set(MANATEE_LIBS manatee_core)

if(MANATEE_DESKTOP)
  pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
  # Also provides --headless (offscreen through EGL, for scripted runs).
  list(APPEND MANATEE_SOURCES src/platform/desktop/desktop_frontend.cpp)
  list(APPEND MANATEE_LIBS PkgConfig::SDL3)
endif()

if(MANATEE_XR)
  pkg_check_modules(OPENXR REQUIRED IMPORTED_TARGET openxr)
  list(APPEND MANATEE_SOURCES
    src/platform/xr/xr_frontend.cpp
    src/platform/xr/egl_binding.cpp)
  list(APPEND MANATEE_LIBS PkgConfig::OPENXR)
endif()

if(MANATEE_OVERLAY)
  list(APPEND MANATEE_SOURCES src/platform/overlay/overlay_frontend.cpp)
endif()

add_executable(manatee ${MANATEE_SOURCES})
target_link_libraries(manatee PRIVATE ${MANATEE_LIBS})
target_compile_definitions(manatee PRIVATE
  MANATEE_HAS_DESKTOP=$<BOOL:${MANATEE_DESKTOP}>
  MANATEE_HAS_XR=$<BOOL:${MANATEE_XR}>
  MANATEE_HAS_OVERLAY=$<BOOL:${MANATEE_OVERLAY}>)
if(MANATEE_OVERLAY)
  target_include_directories(manatee SYSTEM PRIVATE third_party/openvr)
endif()

install(TARGETS manatee RUNTIME DESTINATION bin)
install(DIRECTORY assets/ DESTINATION share/manatee)

if(MANATEE_Q10C)
  # Loaded by the patched libavcodec (patches/ffmpeg/0005) and by the app,
  # both with dlopen; see src/video/q10c/q10c.h.
  pkg_check_modules(VULKAN REQUIRED IMPORTED_TARGET vulkan)
  find_program(GLSLANG glslangValidator REQUIRED)
  set(Q10C_SPV ${CMAKE_BINARY_DIR}/generated/q10c_spv.h)
  add_custom_command(OUTPUT ${Q10C_SPV}
    COMMAND ${GLSLANG} -V --target-env vulkan1.3 --vn q10c_spv -o ${Q10C_SPV} ${CMAKE_SOURCE_DIR}/src/video/q10c/q10c.comp
    DEPENDS src/video/q10c/q10c.comp VERBATIM)
  add_library(manatee_q10c SHARED src/video/q10c/q10c.cpp ${Q10C_SPV})
  target_include_directories(manatee_q10c PRIVATE src ${CMAKE_BINARY_DIR}/generated)
  target_link_libraries(manatee_q10c PRIVATE PkgConfig::VULKAN)
  set_target_properties(manatee_q10c PROPERTIES CXX_VISIBILITY_PRESET hidden)
endif()

if(MANATEE_TESTS)
  enable_testing()
  add_executable(manatee_tests tests/tests.cpp)
  target_link_libraries(manatee_tests PRIVATE manatee_core)
  # Trimmed InnerTube answers the YouTube parsers are tested on.
  target_compile_definitions(manatee_tests PRIVATE MANATEE_TEST_DATA="${CMAKE_SOURCE_DIR}/tests")
  # The test loads the libdns_sd stand-in with dlopen.
  target_compile_definitions(manatee_tests PRIVATE MANATEE_DNSSD_SHIM="$<TARGET_FILE:manatee_dns_sd>")
  add_dependencies(manatee_tests manatee_dns_sd)
  add_test(NAME manatee_tests COMMAND manatee_tests)
endif()
