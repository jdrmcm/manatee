# Putting matinee on the Steam Frame

matinee has run on a Steam Frame (SteamOS, SteamVR/OpenXR 2.19.3, Mesa
26.3 with Zink on Turnip, kernel 7.2) from an SSH shell. Steps marked
**tested** ran on the device; the rest need a person in the headset.

## Build (tested)

`tools/build-aarch64.sh` cross-compiles in a Debian 13 container (cross
compiler and arm64 libraries from Debian; the host needs Docker and no
root). The desktop front end is left out: the headset only needs `--xr`.

```sh
BUNDLE=1 tools/build-aarch64.sh
```

| Output | What |
|---|---|
| `dist-aarch64/bin/matinee` | aarch64 ELF, needs glibc 2.38 or later |
| `dist-aarch64/share/matinee/` | fonts (Noto Sans, the CJK subset, licences) |
| `dist-aarch64/lib/` | with `BUNDLE=1`: 199 libraries (mpv, FFmpeg, curl, SQLite, ...), 200 MB |
| `dist-aarch64/matinee.sh` | runs the program with `lib/` on `LD_LIBRARY_PATH` |

With `BUNDLE=1` the script also downloads the FFmpeg release that matches
Debian's libavcodec (7.1.5), applies `patches/ffmpeg/`, builds libavcodec
alone (with dav1d, as Debian's is) and puts it in `lib/` in place of
Debian's. The build is cached in `build-aarch64/ffmpeg-VERSION/` and redone
when the patches change. Debian's libavcodec also has decoders that only
come through outside libraries (teletext, ARIB captions, JPEG XL images);
the rebuilt one leaves those out.

SteamOS has no libmpv and no OpenXR loader, so the bundle is needed. It
leaves out glibc, libstdc++, the graphics stack (EGL, GL, GLES, gbm, drm,
Vulkan, VA-API, VDPAU) and everything the graphics driver loads itself
(Wayland, X11 and xcb, expat, zlib, zstd, ffi, dbus, systemd, udev). An
older Debian copy of those on `LD_LIBRARY_PATH` stops Mesa from loading:
SteamOS Mesa needs `wl_fixes_interface`, which Debian 13's
libwayland-client lacks, and EGL then finds no display. The rest of the
Debian libraries load fine next to SteamOS glibc 2.43.

## Copy and launch (tested)

1. With the headset paired in the SteamOS Devkit Client, SSH works with the
   client's key. `tools/deploy-frame.sh` copies `dist-aarch64/` with rsync
   (only changed files), to `~/matinee/app/` by default:

   ```sh
   FRAME_HOST=user@host FRAME_SSH_OPTS="-i KEY -o IdentitiesOnly=yes" tools/deploy-frame.sh
   MEDIA=1 ... tools/deploy-frame.sh   # also copies media/ to ~/matinee/media/
   ```

2. Copy a development session if wanted:
   `~/.config/matinee/dev-session.json` (mode 0600).
3. Launch from the SSH shell, logging to a file. No extra environment is
   needed (`XDG_RUNTIME_DIR` comes with the login); the loader finds
   SteamVR through `~/.config/openxr/1/active_runtime.json`, and the
   runtime takes the app without Steam starting it (SteamVR gives it the
   key `system.generated.openxr.matinee.matinee`). No devkit title or
   Steam shortcut is needed.

   ```sh
   ~/matinee/app/matinee.sh --xr --verbose --mute 2> ~/matinee/log.txt
   ```

4. Quit with a script `quit` or the system menu; the log ends with the
   session going through STOPPING, IDLE and EXITING.

## Seeing what the headset shows (tested)

- `shot PATH` in a script writes a flat picture of every layer the app
  sends, drawn from the left eye with a wider field. Passthrough shows
  black in it.
- The devkit tools take a picture of the compositor output, passthrough
  included: `~/devkit-utils/deckard-capture -f /path/out.png` (it turns
  the compositor's local video record on for a moment, reads
  `/dev/video99` and turns it off again).

## What is confirmed on the device

1. **OpenXR runtime and GL binding (tested).** `SteamVR/OpenXR 2.19.3`
   accepts `XR_MNDX_egl_enable` with desktop GL (`runtime wants GL 4.3 ..
   4.6`, context `4.6 (Core Profile) Mesa 26.3.0-devel`, `zink Vulkan 1.4
   (Turnip Adreno (TM) 750)`) and with GLES (`--gles`: `OpenGL ES 3.2`).
   Both reach FOCUSED and play.
2. **Swapchain format (tested).** `GL_SRGB8_ALPHA8` (35907) is offered; the
   eyes get 1728x1728.
3. **Session states (tested).** IDLE, READY, SYNCHRONIZED, VISIBLE,
   FOCUSED, and on quit VISIBLE, SYNCHRONIZED, STOPPING, IDLE, EXITING.
4. **Blend modes (tested).** Two, alpha blend included. The Passthrough
   environment shows the room (seen in a compositor capture).
5. **Extensions (tested).** Cylinder layers, `XR_EXT_hand_interaction`,
   `XR_VALVE_frame_controller_interaction` and
   `XR_FB_display_refresh_rate` are all listed. A curved screen goes out
   as a cylinder layer and shows curved in the compositor capture.
6. **Controller profile (tested).** With the controllers on, both hands
   bind `/interaction_profiles/valve/frame_controller_valve`. Not yet
   checked: what each button does.
7. **Refresh rate (tested, partly).** The runtime offers one rate at a
   time: 120 Hz in some runs, 72 Hz in others, never a list. matinee
   therefore never asks for a change. Whether a list appears in some
   other mode is unknown.
8. **Hardware decode (tested).** See the next section.
9. **Sleep and wake, tracking flags, hand tracking**: untested, need a
   person in the headset.

## Video decode

The decoder is the Iris V4L2 memory-to-memory node `/dev/video-dec0`
(H.264, HEVC, VP9; no AV1). Vulkan video is not there (`Device does not
support the VK_KHR_video_decode_queue extension`), mpv's `drm` and
`drm-copy` are refused (`Unsupported hwdec`), and `auto-safe` ends up in
software decoding.

Outside the app, with SteamOS's FFmpeg 8.0.1, `media/hevc10-4k.mkv` to
null: `hevc_v4l2m2m` 254 fps with 0.7 s of CPU for 60 s of video;
software `hevc` 86 fps (1.4 cores at real time). H.264 1080p: hardware
0.3 s CPU, software 9.7 s, for 60 s of video. AV1 1080p 10-bit (dav1d):
4.8 s CPU for 20 s.

Through the app's mpv (`--hwdec v4l2m2m-copy`) H.264 and 8-bit HEVC decode
in hardware, but two faults keep it from being the default:

- **HEVC Main10 comes out wrong.** FFmpeg asks the driver for NV12 for a
  10-bit stream, the driver accepts, and the picture has wrong colours and
  smeared blocks. SteamOS's own FFmpeg 8 does the same, so it is not the
  bundle. 8-bit HEVC and H.264 come out clean. Most of a typical library
  is HEVC Main10.
- **The player hangs at the end of the file.** When mpv drains the V4L2
  decoder at the end, the core thread stays in `poll()` inside libavcodec,
  playback never reaches EOF, and quitting then hangs in
  `mpv_render_context_free`. A plain libavcodec 7.1 loop that drains the
  same files finishes (it hangs only when 19 of the 20 capture buffers are
  held). More capture buffers (`vd-lavc-o=num_capture_buffers=64`) do not
  help inside mpv. mpv's verbose log shows `mpv_render_context_render() not
  being called or stuck` all through hardware playback and never in
  software playback.

So the default stays `auto-safe`, which is software on this device.

| Clip, all muted | Decoder | Drops | A/V sync max | CPU (100% = one core) |
|---|---|---|---|---|
| hevc10-4k, 170 s looped, 120 Hz | software | 0 | 1.5 ms | 174% |
| hevc10-4k, 40 s | v4l2m2m-copy (picture wrong) | 0 | 0.6 ms | 14% |
| HEVC 8-bit 4K, 60 s looped | software | 0 | - | 66% |
| HEVC 8-bit 4K, until it stopped at the end | v4l2m2m-copy | 113 at the end | - | 9% |
| h264-1080p, 40 s | software | 0 | 0.7 ms | 27% |
| h264-1080p, 40 s | v4l2m2m-copy | 0 | 1.1 ms | 12% |
| av1-1080p (10-bit), 12 s | software | 0 | 0.6 ms | 40% |
| Jellyfin film, HEVC Main10 3840x1600, 90 s streamed | software | 0 | 2.9 ms | not taken |

Ways forward for hardware decode, cheapest first: find why mpv starves the
V4L2 decoder at the drain (the render warning points at mpv's frame
queue); ask for P010 (or Qualcomm's 10-bit format) for Main10 streams,
which needs an FFmpeg patch if the driver offers it; or decode with
FFmpeg directly and hand mpv frames.

## Measurements still to take

- Battery drain per hour of playback.
- GPU frame time with the Theater environment against Void.
- Text legibility at the default screen and the Seat preset.
- Time from launch to the home rows, warm and cold.
- Plane mode on a real trip.

## Checks that need a person in the headset

1. **Buttons.** Each hand alone: trigger selects, squeeze grabs the screen,
   stick scrolls, stick click (tap plays or pauses, hold recenters), right
   A accepts, right B and left bumper go back, right Menu and left View
   open the controls (hold: peek), right bumper peeks, left d-pad moves
   focus.
2. **Hands.** Put the controllers down: the log should show
   `interaction profile ...: /interaction_profiles/ext/hand_interaction_ext`,
   and a pinch should select.
3. **Text and picture.** Read the player bar at the default screen and the
   Seat preset; look for shimmer on the UI panels.
4. **Tracking.** Cover the cameras: the screen stays put, after 3 s the
   plane badge shows and the log says `position tracking lost: orientation
   only`.
5. **Sleep and wake.** Take the headset off mid-film and put it back on:
   playback pauses, the controls show, the position is where it was. The log
   shows the state changes.
6. **Theater.** Pick Theater and say whether it holds the frame rate.
