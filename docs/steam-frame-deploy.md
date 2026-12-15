# Putting Manatee on the Steam Frame

Manatee has run on a Steam Frame (SteamOS, SteamVR/OpenXR 2.19.3, Mesa
26.3 with Zink on Turnip, kernel 7.2) from an SSH shell. Steps marked
**tested** ran on the device; the rest need a person in the headset.

## Build (tested)

`tools/build-aarch64.sh` cross-compiles in a Debian 13 container (cross
compiler and arm64 libraries from Debian; the host needs Docker and no
root). The desktop front end is left out: the headset only needs `--xr`.

```sh
BUNDLE=1 tools/build-aarch64.sh
BUNDLE=1 YOUTUBE=0 tools/build-aarch64.sh   # the Steam build
```

| Output | What |
|---|---|
| `dist-aarch64/bin/manatee` | aarch64 ELF, needs glibc 2.38 or later |
| `dist-aarch64/share/manatee/` | fonts (Noto Sans, the CJK subset, licences) |
| `dist-aarch64/lib/` | with `BUNDLE=1`: 214 libraries (mpv, FFmpeg, curl, SQLite, GStreamer for UxPlay, ...), 198 MB |
| `dist-aarch64/lib/gstreamer-1.0/` | with `BUNDLE=1`: the 11 GStreamer plugins UxPlay uses, 2.6 MB |
| `dist-aarch64/libexec/uxplay` | UxPlay 1.73.7, the AirPlay receiver (GPL-3, a separate program), 460 KB |
| `dist-aarch64/lib/libdns_sd.so.1` | Manatee's own `libdns_sd` for UxPlay, in place of Avahi's (with or without `BUNDLE=1`; see below), 66 KB |
| `dist-aarch64/share/manatee/licenses/` | `LICENSE`, `NOTICE`, the Apache licence for `video/q10c/`, OpenVR's BSD licence, UxPlay's GPL-3 and llhttp's MIT licence; with `BUNDLE=1` also FFmpeg's GPL and licence notes, and `debian/`: `packages.txt` (each Debian package in `lib/` with its version and source package) and each package's copyright file |
| `dist-aarch64/manatee.sh` | runs the program with `lib/` on `LD_LIBRARY_PATH` |

With `BUNDLE=1` the script also downloads the FFmpeg release that matches
Debian's libavcodec (7.1.5), applies `patches/ffmpeg/`, builds libavcodec
alone (with dav1d, as Debian's is) and puts it in `lib/` in place of
Debian's. The build is cached in `build-aarch64/ffmpeg-VERSION/` and redone
when the patches change. Debian's libavcodec also has decoders that only
come through outside libraries (teletext, ARIB captions, JPEG XL images);
the rebuilt one leaves those out.

The script also builds UxPlay (AirPlay, see architecture.md) from its
1.73.7 release archive, checked against a SHA-256 in the script, without
X11 (`-DNO_X11_DEPS=ON`), cached in `build-aarch64/uxplay-1.73.7/`. The
container adds Debian's libplist, OpenSSL, the Avahi `dns_sd` layer and
GStreamer with its base, good, bad and libav plugins. With `BUNDLE=1` the
eleven plugins UxPlay uses (coreelements, app, audioconvert,
audioresample, volume, playback, autodetect, rtp, udp, videoparsersbad,
libav) go to `lib/gstreamer-1.0/`, and their libraries and UxPlay's join
the walk into `lib/`. The app runs the bundled UxPlay with GStreamer
pointed at that folder alone (`GST_PLUGIN_SYSTEM_PATH_1_0`, an empty
`GST_PLUGIN_PATH_1_0`), a registry of its own in the cache folder and no
plugin scanner process, so SteamOS's GStreamer 1.28 and its plugins are
never mixed in.

UxPlay is built against Avahi's `libdns_sd` but runs with
`lib/libdns_sd.so.1` from `src/media/dnssd_shim.c`. SteamOS's
avahi-daemon runs with publishing turned off (`disable-publishing=yes`
and two more in `/etc/avahi/avahi-daemon.conf`), so Avahi's library made
UxPlay fail with `No DNS-SD Server found`, and an app from Steam cannot
change `/etc`. The stand-in hands each service to the app, which
announces it over mDNS itself, beside avahi-daemon (architecture.md,
AirPlay, Announcing). The walk then skips `libdns_sd.so.1`, so no
`libavahi-*` is bundled. The firewall's public zone already lets in UDP
and TCP 1024 to 65535 and mDNS, which AirPlay needs; nothing is changed
on the headset. The bundle grew from 201 MB to 211 MB with UxPlay. The
bundled UxPlay runs on the Frame and its two services show in
`avahi-browse` on the headset; no phone has mirrored to it yet.

### The Steam build

Manatee goes on Steam without its YouTube features. YouTube's terms
forbid reading its internal API, using the TV app's client ID and
downloading videos, so the Steam build leaves out all of it at compile
time: `-DMANATEE_YOUTUBE=OFF` (`YOUTUBE=0` for the script) drops
InnerTube, the YouTube tab and its pages, comments, sign-in with its
client ID and secret, the Lounge cast target, the Firefox cookies
fallback, and yt-dlp and Deno (finding, running and updating them). None
of that code or its text is in the program; check with

```sh
strings dist-aarch64/bin/manatee | grep -iE 'youtube|innertube|googleusercontent|yt-dlp|deno|lounge|firefox'
```

which prints nothing. Paste media URL then takes links to media files
and HLS or DASH playlists only, and says so when given a page address.
Builds from source keep the option on by default, and so does the
script. With `YOUTUBE=0` the script also strips the program.
`tools/steam-depot.sh` makes that build and lays it out as a Steam depot
in `dist-steam/`; [steam-release.md](steam-release.md) covers the upload
and the rest of the release.

Settings, About shows the address of the source code and opens a
Licences page: the MIT licence and `NOTICE` (both built into the
program), with the address as a QR code. `NOTICE` covers the GPL parts of
the headset build (libavcodec, UxPlay, the Debian libraries) and where
their source is. The address comes from the CMake cache variable
`MANATEE_SOURCE_URL`.

### The 10-bit converter

`lib/libmanatee_q10c.so` is the 10-bit converter (`src/video/q10c/`,
built with `-DMANATEE_Q10C=ON`; the container adds Debian's Vulkan headers
and glslang for its compute shader). It links the device's own
`libvulkan.so.1` and so uses SteamOS's loader and Turnip; the bundle ships
no Vulkan loader or driver.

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
   (only changed files), to `~/manatee/app/` by default:

   ```sh
   FRAME_HOST=user@host FRAME_SSH_OPTS="-i KEY -o IdentitiesOnly=yes" tools/deploy-frame.sh
   MEDIA=1 ... tools/deploy-frame.sh   # also copies media/ to ~/manatee/media/
   ```

   It also installs the launcher: `tools/manatee.desktop.in` with the
   app's absolute path filled in goes to
   `~/.local/share/applications/manatee.desktop`, and the icon
   (`assets/icons/manatee.svg`, exported to PNGs beside it) to
   `~/.local/share/icons/hicolor/<size>/apps/manatee.png` (16 to 256 px,
   and the SVG under `scalable/apps/`), then touches
   `~/.local/share/icons/hicolor`. Steam looks icons up through GTK, which
   reads a theme folder's contents once and looks again only when the
   folder's own time changes; icons copied in while Steam ran were never
   seen ("Icon 'manatee' not present in theme" in the journal). The entry runs
   `manatee.sh --xr` through bash: SteamOS hides launchers whose program
   is a shell script outside Developer Mode. Manatee then shows in the
   Steam menu's bottom bar. `LAUNCHER=0` leaves the launcher alone (test
   copies in another `FRAME_DIR`).

   With the launcher it also writes the systemd user unit for background
   downloads, `~/.config/systemd/user/manatee-downloads.service`
   (`ExecStart="<app>/manatee.sh" --download-service`), and runs
   `systemctl --user daemon-reload`. The app writes the same unit itself
   when it is missing or points elsewhere. Home is on a persistent
   partition on SteamOS, so the unit survives updates. The service logs
   to `~/.local/state/manatee/downloads.log`;
   `systemctl --user status manatee-downloads` shows whether it runs.

   The app used to be called matinee. After installing, the script stops,
   disables and removes the old `matinee-downloads.service`, removes the
   old launcher and icons, and removes `~/matinee/app` unless that copy is
   still running. It leaves the app's folders: the app moves
   `~/.config/matinee`, `~/.local/state/matinee`, `~/.cache/matinee`,
   `~/.local/share/matinee` and a card's `matinee` folder to the new name
   on its next start (architecture.md, The old name).
   `~/manatee/app/manatee.sh --migrate-only` does that from SSH without
   starting anything else and prints the folders in use.

2. Copy a development session if wanted:
   `~/.config/manatee/dev-session.json` (mode 0600).
3. Launch from the SSH shell, logging to a file. No extra environment is
   needed (`XDG_RUNTIME_DIR` comes with the login); the loader finds
   SteamVR through `~/.config/openxr/1/active_runtime.json`, and the
   runtime takes the app without Steam starting it (SteamVR gives it the
   key `system.generated.openxr.manatee.manatee`). No devkit title or
   Steam shortcut is needed.

   ```sh
   ~/manatee/app/manatee.sh --xr --verbose --mute
   ```

   The log goes to `~/.local/state/manatee/manatee.log` in every case,
   from the Steam bar too (the last five runs are kept).

   Overlay mode starts the same way with `--overlay` in place of `--xr`
   ([overlay.md](overlay.md)).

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
   environment showed the room (seen in a compositor capture); it is a
   switch over the environment now.
5. **Extensions (tested).** Cylinder layers, `XR_EXT_hand_interaction`,
   `XR_VALVE_frame_controller_interaction` and
   `XR_FB_display_refresh_rate` are all listed. A curved screen goes out
   as a cylinder layer and shows curved in the compositor capture.
6. **Controller profile (tested).** With the controllers on, both hands
   bind `/interaction_profiles/valve/frame_controller_valve`. Not yet
   checked: what each button does.
7. **Refresh rate (tested, partly).** The runtime offers one rate at a
   time: 120 Hz in some runs, 72 Hz in others, never a list. Manatee
   therefore never asks for a change. Whether a list appears in some
   other mode is unknown. When the runtime says 120 Hz, SteamVR still
   switches the session to 72 Hz right after it starts (its log: "Request
   to change refresh to 72.000000Hz") with no change event; the app
   follows the frame period instead (architecture.md, Presenting frames
   in XR).
8. **Hardware decode (tested).** See the next section.
9. **Sleep and wake, tracking flags, hand tracking**: untested, need a
   person in the headset.

## Video decode

The decoder is the Iris V4L2 memory-to-memory node `/dev/video-dec0`
(H.264, HEVC, VP9; no AV1). Vulkan video is not there (`Device does not
support the VK_KHR_video_decode_queue extension`), and mpv's `drm` and
`drm-copy` are refused (`Unsupported hwdec`): its DRM path is for
stateless decoders. Manatee uses `v4l2m2m-copy` through a patched
libavcodec (see Build) and falls back to software for anything the
hardware cannot do.

### What the decoder offers (tested)

From a probe that feeds a stream and reads the driver's answers:

- Before a stream starts the capture side lists Q08C (Qualcomm compressed
  8-bit), NV12, NV21, Q10C (compressed 10-bit), AB24 and QC24.
- After the source change for an 8-bit stream NV12 works and is clean.
- After the source change for a **10-bit HEVC** stream it lists **only
  Q10C**. TRY_FMT and S_FMT still accept NV12 (and turn P010, TP10 and
  NV15 into Q10C), but with NV12 the decoder writes the 10-bit sample
  values clipped to 255 into 8-bit samples (software Y 311 comes out 255,
  Y 171 comes out 171) and keeps references the same way, so colours are
  wrong and motion smears. FFmpeg kept the NV12 it chose before the stream
  started: that is the broken Main10 picture.
- The driver settles the stream's format within 2 ms of the first packet,
  before the source change event is read. In between it reports NV12 at
  the stream's size (3840x2176 for a 3840x2160 stream, 3840x1600 for a
  3840x1600 one), which is what FFmpeg read when it made its capture
  buffers. See the firmware crash below.
- Q10C is UBWC-compressed TP10. Its size (16736256 bytes at 3840x2160,
  line pitch 5120) matches the NV12_BPP10_UBWC layout: Y metadata, Y,
  UV metadata, UV. No other 10-bit format is offered: this driver has no
  P010.
- `V4L2_CID_MIN_BUFFERS_FOR_CAPTURE` is not supported; any capture count
  asked for is granted. `VIDIOC_EXPBUF` exports capture buffers as dmabufs.
- Decode speed, 10-bit into Q10C: 248 fps at 4K. A drain with STOP ends
  with an empty buffer flagged LAST.
- Zink accepts EGL dmabuf imports with the Qualcomm compressed modifier
  only for RGB formats (AB30, AB24 and others), not for NV12 or P010.
  Importing Q10C planes as AB30, AB24, AR24 or GR32 with that modifier
  succeeds, but only the tiles the decoder left uncompressed come out
  right: the GPU decompresses TP10 differently. GL cannot read Q10C.
- Turnip's Vulkan can (the FramePlayerX method): a plane bound as a
  compressed 32-bit image, its texture descriptor rewritten to the GPU's
  TP10 format, reads exactly. 3840x1600 Q10C is 12369920 bytes, as the
  layout arithmetic gives.
- GStreamer on the device has no V4L2 plugin; there was nothing to learn
  from it.

### 10-bit HEVC through Q10C (tested)

See `architecture.md` for how it works. On the device (SteamOS 0.5.9,
Mesa 26.3, Turnip on Adreno 750) the converter's checks pass in 18 ms.

- **Bit-exact.** A tool decodes the same packets with `hevc_v4l2m2m` and
  with FFmpeg's software decoder and compares every sample: no difference
  in 403 pictures of the Main10 clip from 25 s, 300 of the HDR10 clip, and
  of a streamed HDR10 film (3840x1600): 2603 from the start, 303 from
  709 s, 603 from 3620 s.
- **Through mpv.** Frames drawn headless by the same libmpv path, hardware
  against software, same frame: Main10 SDR 66.5 dB PSNR (max difference 2
  of 255), HDR10 tone mapped 54 dB (max 8). The decoded samples are the
  same; the rest is mpv's upload and peak detection.
- **HDR10 needed two fixes** (patch 0006): the PQ transfer the driver
  reports was dropped, and the mastering display and light level SEI
  never reached the frames, so mpv tone mapped from 10000 nits instead of
  1000 (18 dB against software before, 54 dB after).
- **Speed.** About 200 fps for decode plus conversion at 4K; the GPU pass
  takes 2.3 to 4.5 ms a picture.
- **Fallback.** With `MANATEE_Q10C=0`, or on any converter failure, the
  10-bit stream fails at the source change and plays in software as
  before.

### The firmware crash (found and fixed)

One HDR10 film (3840x1600) crashed the Iris firmware whenever it reached
the hardware decoder, with SteamOS's FFmpeg too: SMMU translation faults
from the video block, then `received system error of type 0x5000003`
and a firmware reload. It was not the content. FFmpeg makes its capture
buffers right after the first packet, from the format the driver reports
then, and remade them at the source change only if the size had changed.
For a 3840x2160 stream the early format was NV12 3840x2176, so they were
remade. For 3840x1600 the early NV12 had the final size, so decoding
resumed on 8-bit buffers for a 10-bit stream and the firmware wrote past
them. Patch 0007 remakes the capture buffers at the first source change
and on any format change. The film then decodes in Q10C with no fault.
Any 10-bit stream whose height is a multiple of 16 was at risk (2160 is
not: 2176). Tested once each way; no other crash since.

The same film then showed grey for its whole black opening GOP, and again
for a GOP at 82 s: Iris flagged every picture there as failed. The cause
was FFmpeg's `hevc_mp4toannexb` filter, which the V4L2 decoders use. It
put the PPS from the file header right before each keyframe, after the
keyframe's own PPS, so a GOP whose PPS differs from the header's (other
QP and reference defaults) decoded with the wrong one. FFmpeg's software
decoder does not use the filter. Patch 0009 keeps a keyframe's own
parameter sets; the first 2603 pictures of the film, and 603 from 3620 s,
are then exact with nothing dropped. Patch 0008 stays as a guard: pictures
the driver flags as failed go back to it instead of out as grey, and 720
in a row fail the decode so mpv goes to software.

### Picture size (found and fixed)

Iris pads decoded pictures and reports the padded size as the capture
format: 1920x1088 for 1080p (H.264 and HEVC, 8 and 10-bit), 1920x832 for
8-bit 1920x804, 1920x816 for 10-bit 1920x804, 3840x2176 for 8-bit 2160p.
3840x1600 and 10-bit 2160p are not padded. FFmpeg passed the padded size
on, so mpv showed the padding under the picture (dark green rows for
1920x804) and took the screen shape from it: aspect 1.765 instead of 1.778
for 1080p, 2.31 instead of 2.39 for 1920x804. The pixels themselves were
right and square, so nothing was stretched, but the picture sat in a frame
of the wrong shape.

The driver gives the visible part as the compose rectangle of the capture
queue (1920x1080, 1920x804). Patch 0010 reads it at each source change and
puts it on the frames as crop fields, which libavcodec applies. Checked on
the device with 1080p H.264, 8 and 10-bit HEVC, 1920x804 in all three,
3840x1600 8 and 10-bit, and 3840x2160 8 and 10-bit:

- Decoder against software, every frame of the first 100: same size, no
  sample different in the visible area.
- Through mpv, headless, for the 1080p and 1920x804 clips and 10-bit
  3840x1600, hardware against software at the same paused frame:
  `video-params` 1920x1080, 1920x804 or 3840x1600 with the same aspect as
  software, the picture on the same rows, 66 to 72 dB PSNR (max difference
  2 to 4 of 255, mpv's upload). Before the fix 15 to 19 dB for the padded
  ones.
- In XR the app's STATS line shows `size=1920x1080` for 1080p in hardware.

### Setup race with 10-bit streams (found and fixed)

A 5760x2880 10-bit HEVC clip failed at once every time, and a 3840x2160
one at times, with `capture buffer[0] initialization (Invalid argument)`,
and played in software. FFmpeg read the capture format (NV12) after the
first packet and asked for 20 buffers; the driver settled on Q10C during
the millisecond that took and refused the first one. Patch 0012 reads the
format again and makes new buffers. After it, 5760x2880 and 3840x2160
10-bit start in hardware every time (4 and 7 runs), and the first 40
pictures of each match software decoding exactly.

### H.264 in Matroska stalled at the start (found and fixed)

H.264 in an MKV file gave no picture: the decoder stalled for 2 s and the
decode failed. FFmpeg set the capture queue up before the driver had read
the stream's format, and again when the driver announced it. mpv flushes
the decoder after the first packet of a Matroska file, and that flush fell
between the two. The driver then refused `V4L2_DEC_CMD_START` (`EBUSY`)
and gave up the session. The same clip through mpv's lavf demuxer, which
does not flush there, played.

Some H.264 starts and seeks also crashed the firmware (`received system
error of type 0x5000003`). Patch 0013 waits for the format and sets the
capture queue up once. After it, ten H.264 clips played in hardware, with
three seeks each, and the kernel log showed no firmware crash.

### Seeking dropped some videos to software (found and fixed)

On some HEVC streams the driver refuses the flush of every seek with
`EBUSY` and gives up the session (`session error received 0x4000005:
insufficient resources`): hdr10-4k and 5400x2700 8-bit at 60 fps do this,
5760x2880 10-bit and 7680x3840 10-bit do not. Asking for 8 or 12 capture
buffers instead of 20 changes nothing. One seek then put the video on the
processor.

Patch 0015 opens a new session with the first packet after the seek, which
takes 0.01 to 0.08 s. 45 seeks in a row in hdr10-4k and 10 in the
5400x2700 clip stayed in hardware, with memory and open files steady. The
picture after four seeks is the software decoder's, exactly in 8-bit and
within rounding in 10-bit (PSNR 74 dB). The kernel still logs the session
errors.

### Largest picture (tested)

The driver lists sizes up to 8192x8192. With FFmpeg's usual 20 capture
buffers, 8-bit HEVC works at 6400x3200 and not at 6720x3360:
`VIDIOC_STREAMON` returns `ENOMEM`, and the kernel logs `session error
received 0x1000006` and a videobuf2 warning. The firmware does not
restart, and the decoder works again for the next file.

Patch 0014 asks for 8 buffers above 6400x3200 (before patch 0013, 8
failed too). 7680x3840 HEVC then plays in hardware through mpv, 8-bit at
30 fps and 10-bit at 60 fps, with three seeks each. 8192x4096 still fails
the same way and plays in software.

Decode speed, HEVC, from a small tool on the bundled libavcodec that also
copies each picture out, as mpv does:

| Clip | Frames per second |
|---|---|
| 3840x2160 10-bit | 237 to 250 |
| 5760x2880 8-bit | 126 |
| 5760x2880 10-bit | 158 to 168 |
| 6400x3200 8-bit | 128 |
| 6720x3360 8-bit, 8 capture buffers | 108 |
| 7680x3840 8-bit, 8 capture buffers | 70 and 97 (two runs) |

### Failure in the middle of a file (found and fixed)

When the hardware fails mid-file (a firmware crash does that; patch 0011
adds `MANATEE_V4L2_FAIL_AFTER=N` to force it after N frames), mpv moves to
software within 0.1 s but starts the new decoder at the next packet, with
no reference pictures. Until the next keyframe, which can be 10 s away,
H.264 froze (5.3 s on the test clip) and HEVC showed broken pictures. The
app now seeks, exact, to the position of the first error, so software
decodes again from the keyframe before it. In XR, failing at 4.8 s of
1080p H.264, 8-bit HEVC and 10-bit HEVC, the position held for 0.4 to 0.6 s
and went on from 4.8 s with no drops, and a capture after it shows a clean
picture. The worst case is a failure just before a keyframe in a 4K 10-bit
file with 10 s keyframe intervals: software then decodes 10 s of 4K to get
back, and the picture held for about 3 s (failure at 9.8 s of hevc10-4k).
No error shows in the app in any case. The next file of that codec and
depth tries the hardware again (see Policy).

### The end-of-file hang (fixed)

FFmpeg 7.1's V4L2 decoder wrapper has no flush callback. At the end of a
file mpv flushes the decoder (and it does on every seek). The wrapper
stayed in its draining state while the driver had stopped, and capture
buffers mpv released went back to the driver, so the next receive waited
in `poll()` with no timeout: playback never reached EOF and quitting hung
behind it. libavcodec also calls the wrapper again after it has returned
EOF. The patches add a flush (restart the bitstream queue; after a
finished drain send `V4L2_DEC_CMD_START`, since cycling the capture queue
there leaves Iris returning nothing), return EOF at once after the drain,
and bound every wait to 2 s (a drain that does not end finishes, a
decoder that returns nothing fails the decode and mpv goes to software).
The patched library plays to EOF, loops, seeks before and after the end,
and quits in under half a second, headless and in XR.

Two more faults turned up on the way. When mpv closes the decoder while it
still holds a decoded frame (as on every fallback to software), the last
release logged through a freed codec context and crashed. And a Main10
stream crashed the Iris firmware outright (`received system error of
type 0x5000003` in the kernel log), SteamOS's own FFmpeg 8 included (the
cause and fix are above); the driver reloads the firmware and the decoder
may come back as a new `/dev/videoN`, while `/dev/video-dec0` keeps
pointing at the old one. Poll
then reports an error at once instead of timing out. The patches fail the
decode in both cases. A firmware crash also seems to upset SteamVR: an app
in XR at the time crashed inside `xrEndFrame` twice.

### Policy

The default `hwdec` on the device is `v4l2m2m-copy,auto-safe` when a V4L2
decoder is found (the `/dev/video-dec0` link, or a video4linux device
named as a decoder), see `video/decode_policy.h` and `architecture.md`.

- 8-bit HEVC and H.264 decode in hardware.
- 10-bit HEVC decodes in hardware, local or streamed, when the Q10C
  converter works (the app asks it at start; the log says `10-bit HEVC:
  hardware, Q10C converted on the GPU`). Otherwise streams the server says
  have more than 8 bits go straight to software, and a 10-bit local file
  fails at the source change within 0.1 s and mpv restarts it in software
  (picture 0.3 to 0.8 s after load, no error shown).
- 10-bit H.264 and VP9 and anything over 10 bits go to software.
- AV1 has no V4L2 decoder; mpv's Vulkan attempt fails at once and dav1d
  decodes it.
- A file the hardware fails on goes on in software, from the same
  position when the failure comes mid-file (see above). The next file of
  the same codec and bit depth tries the hardware again, since a failure
  can be a one-off (a capture buffer request that fails once). After three
  failed files in a row, that codec and depth starts in software for the
  rest of the session; a file that plays in hardware with no error resets
  the count. Hardware that gives 8-bit pictures for a 10-bit stream does
  so every time, so that codec and depth goes to software at once.
  `--hwdec` or `video.hwdec` turns the policy off.

### Measurements (tested)

In XR with the patched build, muted, process CPU over the window shown
(100% = one core). The headset was not worn, so the session stayed at
SYNCHRONIZED and the runtime ran 120 Hz (72 Hz in one stream run). No run
logged `mpv_render_context_render() not being called or stuck`.

| Clip | Decoder | Run | Drops | A/V sync max | CPU |
|---|---|---|---|---|---|
| HEVC 8-bit 4K, 20 s | v4l2m2m-copy | 9 passes (loop), a seek, EOF, quit | 0 | 0 (no audio) | 18% over 160 s |
| h264-1080p, 60 s | v4l2m2m-copy | 3 passes, a seek, EOF, quit | 0 | 42 ms (one frame, at a seek or loop) | 16% over 160 s |
| hevc10-4k (Main10), 60 s | software after fallback | 3 passes, a seek, EOF, quit | 0 | - | 182% over 160 s |
| Jellyfin film, HEVC Main10 HDR10 3840x1600, streamed | software (server bit depth) | 2 min, a seek | 0 | 2.0 to 2.9 ms | 181% over 120 s |
| av1-1080p (10-bit), 20 s | dav1d | 4 passes, a seek, EOF, quit | 0 | - | 48% over 60 s |
| hevc10-4k (Main10), 60 s | v4l2m2m-copy, Q10C converted | 55 s, seek, 55 s, seek, EOF, quit | 0 | 0.8 ms | 19% over 130 s |
| hevc10-4k, same script | software (`--hwdec no`) | as above | 0 | 0.6 ms | 199% over 130 s |
| hdr10-4k (Main10 HDR10), 20 s | v4l2m2m-copy, Q10C converted | 8 seeks back to the start, EOF, quit | 0 | 1.0 ms | 19% over 135 s |
| Jellyfin film, HEVC Main10 HDR10 3840x1600, streamed | v4l2m2m-copy, Q10C converted | 80 s from the start, seek to 60 min, 85 s | 0 | 6.1 ms | 23% over 160 s |
| HEVC Main10 1080p24, 10 Mbit/s, grain, 4 min | v4l2m2m-copy, Q10C converted, 1920x1080 | 200 s | 0 | 0.7 ms | 16% over 196 s |
| same | software (`--hwdec no`) | 200 s | 0 | 0.6 ms | 65% over 196 s |

The same clips in software before: HEVC 8-bit 4K 66%, h264-1080p 27%.
Quit took under 0.5 s after the script's last step in every run. Frames
captured headless through the same libmpv, libavcodec and GL path are
clean for 8-bit HEVC in hardware and for Main10 after the fallback.

The Q10C rows and the 1080p Main10 rows ran at 72 Hz; the converter took
2.56 ms of GPU time a 1080p picture on average (4973 pictures). So HEVC Main10, most of a real library, now
costs about a fifth of a core instead of two, the same as 8-bit. The
conversion itself takes 1.5 to 4.5 ms of GPU time a picture.


## Frame presentation (tested, headset idle)

"Every 5 seconds or so it jumps back and forth between 2 frames a few
times and then continues" (a 1080p HEVC Main10 23.976 fps episode,
streamed and downloaded, software decode too). The journal of those runs
showed SteamVR switching the session to 72 Hz while the app had been told
120 Hz, and its compositor reporting "Failed to signal gpu fence" every
few tens of seconds.

The frame log (`MANATEE_FRAMELOG=1`, `MANATEE_XR_RENDER=always`, testing.md)
on `media/frames-1080p.mkv` with subtitles on, brightness 50%, Night on,
Passthrough, 72 Hz (the only rate the runtime gave):

| Build | Run | GPU done after the draw | Display frames per picture | back / stale / reverse |
|---|---|---|---|---|
| before (release at once) | 90 s, hardware | 11.9 ms median, 74 ms max (measured with a wait before release) | 3; 2 and 4 in half-second bursts every 13.9 s (63 of 2160) | 0 / 0 / 0 |
| after | 290 s, hardware (Q10C) | released a frame later: wait 0.03 ms median, 7.5 ms max | 3; one 4 every 13.6 s (21 of 6957) | 0 / 0 / 0 |
| after | 292 s, software | 0.03 ms median, 8.0 ms max | 3; one 4 every 13.6 s (24 of 7005) | 0 / 0 / 0 |
| after | 164 s, library item streamed from the fake server, local address dropped at 75 s | 0.03 ms median, 0.2 ms max | 3; one 4 every 13 s (12 of 3888) | 0 / 0 / 0 |

The app never drew an older picture or acquired an image without drawing
it, before or after. What the app could not see is the compositor: with
the headset idle it does not compose. Before the fix every video image
went to the compositor about 12 ms before the GPU had finished it, at the
GPU's idle clocks; a compositor that samples it then shows the image's
old content, a picture from three frames earlier. That fits the report,
and the bursts of 4, 2, 4, 2 at each film and display drift (every 13.9 s
at 72 Hz) look like a picture going back and forth too. Both are fixed.
Work per frame stayed at 0.5 ms median, under 3 ms at the 99th
percentile, with position saves every 3 s and progress reports running.

A run in the headset should show, in `frames.log` through
`tools/framecheck.py`: display 72 (or 120) Hz, shouldRender off in a
handful of frames at most, back, stale and reverse 0, cadence all 3 (5 at
120 Hz) except one 4 (6) about every 14 s (8 s at 120 Hz), and GPU wait
at release under a few ms. If the picture still jumps, `back` or a
cadence other than that marks the frames, and `MANATEE_XR_RELEASE=now`
gives the old release for comparison.

## Measurements still to take

- Battery drain per hour of playback.
- GPU frame time with a panorama against Void, and the time an 8192x4096
  panorama takes from the pick to showing (decode about 0.2 s on one core,
  measured; the upload in 8 MB strips is not).
- Text legibility at the default screen and a small near one (1.3 m wide at 1.25 m).
- Time from launch to the home rows, warm and cold.
- Plane mode on a real trip.

## Checks that need a person in the headset

0. **AirPlay.** In Settings turn AirPlay on: the status says Ready, the log
   says `airplay: UxPlay 1.73.7`, `airplay: ready` and `mdns: announcing
   "Manatee" (_airplay._tcp, ...) as manatee-XXXX.local on wlan0 ...`, and
   `avahi-browse -rt _airplay._tcp` lists `Manatee` with that host name
   (`_raop._tcp` lists `<MAC>@Manatee`). It works on the headset itself.
   A machine whose firewall drops mDNS (firewalld's public zone without
   the `mdns` service) lists nothing, not even other AirPlay devices;
   `dig @<headset> -p 5353 _airplay._tcp.local PTR` gets past that. If the status
   says Not running, `airplay.log` beside `manatee.log` has UxPlay's
   reason (a missing GStreamer part shows as `Required gstreamer plugin`).
   Then, on an iPhone on the same Wi-Fi:
   - Control Center, Screen Mirroring: `manatee` is listed. Pick it from
     the home page and from a film playing: the notice says "<phone>
     connected", the phone's screen shows within a second or two, sound
     plays from the headset, and the phone's volume buttons change it.
   - The delay: tap the phone and watch the headset; say roughly how far
     behind it is, whether sound and picture match (a video in Safari),
     and whether motion is smooth (jerky or jumping motion would mean the
     phone reorders pictures, and the decoder's `low_delay` flag must go).
   - A still phone screen for a minute: the picture stays and the sound
     does not crackle (crackle: raise the 30 ms sound buffer).
   - Turn the phone: the screen narrows to a portrait shape keeping its
     height, and widens again; say whether the picture is pillarboxed
     inside a wide frame instead (older iOS did that).
   - Stop mirroring on the phone: the page before comes back. Mirror
     again, then press Back (or Close on the controls): the phone shows
     mirroring has stopped; it can connect again.
   - Take the headset off while mirroring: the phone is let go.
   - Netflix or Apple TV while mirroring: black, as the Settings note says.
   - Leave Manatee hidden for five minutes: `manatee` leaves the phone's
     list; show it again and it comes back.
   - Optional: a second iPhone mirroring while the first does takes over.

1. **Buttons.** Each hand alone: trigger selects (press and drag scrolls),
   squeeze grabs the screen, stick moves focus, stick click (tap plays or pauses, hold recenters),
   A and d-pad down accept, B and d-pad left go back, Y and d-pad up open
   the controls, either bumper turns ray tilt on or off with a notice.
   Check the log for `bindings for
   /interaction_profiles/valve/frame_controller_valve rejected` (the
   runtime refused the right Y button or the haptic outputs; the profile
   goes in again without them).
2. **Hands.** Put the controllers down: the log should show
   `interaction profile ...: /interaction_profiles/ext/hand_interaction_ext`,
   and a pinch should select.
3. **Text and picture.** Read the player bar at the default screen and a
   small near one; look for shimmer on the UI panels.
4. **Tracking.** Cover the cameras: the screen stays put, after 3 s the
   plane badge shows and the log says `position tracking lost: orientation
   only`.
5. **Sleep and wake.** Take the headset off mid-film and put it back on:
   playback pauses, the controls show, the position is where it was. The log
   shows the state changes.
6. **Environments.** Open the picker from the quick bar's Environment
   tile: thumbnails and names, the current one checked. Pick each in turn:
   a short fade out and in, no stutter while it loads, the frame rate
   holds, no line where the picture's edges meet (look behind you) and
   nothing odd straight up or down. Say whether 8192 px looks sharp
   enough, whether the dimming during a film suits, and whether any
   panorama should be turned (`yaw` in its `info.json`). Passthrough on
   shows the room over it; off brings it back.
7. **Background downloads.** Queue a long download, quit from the system
   menu: `systemctl --user status manatee-downloads` is active and
   `downloads.log` shows progress. Close Manatee from Steam instead of
   quitting and check the same (if Steam kills it without a signal, the
   Manatee log ends without `downloads: ... left for the background
   service`, and nothing starts). Start Manatee mid-download: the log
   says `taken over from the background service`, and the download
   carries on. Leave it to finish: the Downloads tab says how many
   finished while closed.
8. **Finish on the charger.** Set it, queue a long download, plug in and
   quit: `systemd-inhibit --list` shows Manatee and `downloads.log` says
   `on the charger, sleep held off`. Check that the headset stays awake
   when put down or when its sleep button is pressed (Steam may suspend
   another way that ignores the lock), that unplugging releases it within
   5 s, and which file under `/sys/class/power_supply` reports the
   charger (`grep . /sys/class/power_supply/*/{type,online,status,scope}`).
9. **Turning the screen.** Point just outside a corner: the bracket lights
   (resize) and a thin arc shows round the corner; a little further out
   the arc lights (turn). Drag the arc round: the screen turns in 15 degree steps, each step shows its
   angle over the screen and ticks in the controller. A double press on
   the arc levels it. The picture's own corners take clicks (a button in
   a corner of a page). Say whether the ticks can be felt (they are
   faint on purpose) and whether the arc is easy to find.
10. **Pinned.** Pick Pinned and hold the head still, then breathe and
   talk: the screen stays still. Turn the head 40 degrees, then look up
   and down: the screen follows at once, smoothly, stays upright, and
   comes to rest in front with no jolt at either end. Turn fast: it never
   drops out of view. Lean and stand up: it comes along. Say whether the
   zone (1.5 degrees, 2 cm), the speed and the lag cap (15 degrees)
   (`PinFollow` in `scene/anchor.h`) feel right.
11. **The player's panels.** Open the controls and the view menu at the
   default screen, then make the screen small (a corner drag) and huge:
   the controls and the menu keep their size in view, about a hand's
   width at arm's length for the menu. Say whether they feel too small
   or too big, and whether the 20 px captions read without effort. On a
   small screen the controls hang under it, the menu under them; on a
   huge one both stay within easy reach of the eyes.
12. **Reset screen.** Make the screen small, push it far off to one side
   and turn it, then press Reset screen in the view menu: it glides back
   in front, level, 2.8 m wide at 2.4 m, flat or curved as it was. The
   tile reads Undo reset for six seconds; pressing it puts the screen
   back. Say whether the glide is too quick or too slow and whether the
   tile is hard to hit by accident.
13. **The glass over bright skies.** With Lakeside and Beach, read the
   dim lines on Settings and a detail page, and the keyboard on Search:
   say whether anything looks washed out, milky or too dark, and whether
   the glow under the ray shows clearly on keys, rows and cards.
14. **Steam button.** Start Manatee from the Steam bar: nothing shows
   until the session is focused, then the home page fades in. With a film
   playing, press the Steam button: after a moment the screen, menus,
   rays and environment fade out over a quarter second while the sound
   goes on, and the system menu or passthrough shows cleanly (no frozen
   screen, no black box behind the menu). The log shows `lifecycle
   visible`. Press it again: everything fades back in and the controls
   work at once. Tap the button twice quickly: no flicker. Say whether
   the room or black shows behind the system menu, and whether the fade
   looks smooth (the screen is drawn into the projection layer during
   the fade, so it may look a little softer for that quarter second).
15. **The new name.** After the first deploy as Manatee, the Steam bar
   shows Manatee (one entry, no Matinee left) with its icon. Start it:
   still signed in to Jellyfin, Seerr and YouTube, settings and the
   screen's place kept, the phone still paired for YouTube casting, and
   Jellyfin's dashboard shows the same device under the name Manatee
   (Steam Frame), not a new one. Downloads on internal storage and on the
   card play; the Downloads tab lists them all.
