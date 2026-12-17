# Architecture

Manatee is one C++20 program with no engine. A shared core (`App`) owns
playback, the screen, the UI, the library browser and input handling. Front
ends feed it input and show what it draws.

```
src/
  main.cpp              options, picks a front end
  app/                  the core: App, panel host, player controls, scripted input
  browse/               the library browser: screens, cards, navigation
  media/                repository interface, Jellyfin client, Seerr client,
                        local store, image loader, playback reporting,
                        downloads, offline library, progress sync, media
                        addresses, yt-dlp, YouTube's InnerTube API, the
                        Lounge cast target, the Jellyfin remote-control
                        session, the AirPlay receiver (UxPlay, its relay,
                        the mDNS responder that announces it, the libdns_sd
                        stand-in), media buttons over D-Bus (no GL, no UI)
  net/                  HTTP and websockets over libcurl
  core/                 math, settings file, XDG paths, logging, task pools,
                        subprocesses (also on a pseudo-terminal)
  gfx/                  GL loader, shaders, 2D painter, fonts, scene renderer,
                        texture cache, panorama loading
  ui/                   UI tree, layout, widgets, virtual lists, text layout,
                        keyboard, focus, animation, panels
  scene/                screen placement and grab math, layer description,
                        head tracking stabiliser, the anchor (follow, lock,
                        pinned), the place of a panel beside the screen,
                        the environment folders, the fade without focus,
                        the way a 180/360 video and its panels face
  input/                device-neutral input frame, tap and hold, ray
                        filter, simulated tracking faults
  video/                VideoBackend interface, the libmpv backend, the
                        hardware decode policy, 3D and 180/360 layouts, the
                        stills on the Files page
    q10c/               libmanatee_q10c: the Steam Frame decoder's 10-bit
                        pictures to P010 on the GPU (Vulkan), for libavcodec
  platform/
    egl_context.*       windowless EGL context (headless, OpenXR)
    desktop/            SDL3 window and the offscreen headless mode
    xr/                 OpenXR session, actions, layers; graphics binding
    overlay/            SteamVR overlay app (OpenVR): an overlay per layer,
                        its own laser, IVRInput, the background dim (see overlay.md)
tests/tests.cpp         screen math, settings, focus, JSON mapping, cache, lists,
                        store migration, volumes, download queue, sync rule,
                        Seerr mapping, request states, merged search,
                        detail page facts and badges, people, ratings,
                        XR overlay cards,
                        stabiliser, pinned placement and mode switches,
                        the comments panel beside or over the screen,
                        accent options, input and playback rules, track
                        choice, 3D and 180/360 layouts, stills of local files,
                        page stack, media
                        addresses, yt-dlp and
                        Deno handling, subprocesses, InnerTube parsing,
                        the YouTube repository and download queue, the
                        Lounge messages, state machine and session, the
                        Jellyfin remote-control messages, queue and session,
                        AirPlay (UxPlay's lines, the session, the relay, the
                        receiver), mDNS messages and the responder,
                        libdns_sd with the announcer, and media buttons on
                        private D-Bus daemons
tests/innertube/        trimmed InnerTube answers the parsers are tested on
tests/lounge/           bind chunks in the shapes YouTube sends
tools/                  test clip generator, fake Jellyfin, Seerr, YouTube
                        and Lounge servers, a fake UxPlay and iPhone, network shim for offline tests, CJK font
                        subset, aarch64 cross build
assets/fonts/           Noto Sans and a Noto Sans CJK JP subset (OFL)
assets/environments/    the bundled panoramas (Poly Haven, CC0)
patches/ffmpeg/         V4L2 decoder fixes built into the aarch64 libavcodec
third_party/openvr/     the OpenVR SDK header (BSD-3), for the overlay mode
NOTICE                  the Apache-2.0 method adapted in video/q10c/
```

Two static libraries split the code: `manatee_media` (core, net, media) has
no GL, OpenXR or UI include and links only libcurl, SQLite, nlohmann-json,
libjpeg-turbo, libwebp, libpng, zlib and libdbus, so another front end can reuse it.
`manatee_core` adds graphics, UI, video and the app.

## Frame flow

Every loop iteration, in both front ends:

1. The front end builds an `InputFrame`: head pose with the runtime's
   validity flags, pointers (ray, select, grab, stick), discrete nav keys,
   and an analog nav stick.
2. `App::update` passes the head through the stabiliser (see Plane mode
   and tracking), runs callbacks queued by worker threads (`MainQueue`),
   uploads finished artwork, handles input, moves the screen, runs
   animations and builds a `SceneFrame`.
3. `App::renderSurfaces` draws a new video frame into the screen surface if
   mpv has one, the browser into its surface if it changed, and each UI
   panel only if something in it changed.
4. The front end shows the `SceneFrame`:
   - XR: each `Layer` becomes a quad or cylinder composition layer (two
     for 3D video, one per eye); the projection layer holds the environment
     or a 180/360 video, and any layer the runtime cannot
     show (`inProjection`). Rays, cursors and corner handles go out last, as
     small quad layers (see Overlay in XR).
   - Desktop: `SceneRenderer` draws the same layers as meshes from a virtual
     head, then the overlay, then encodes to sRGB for the window.
   - SteamVR overlay (`--overlay`): each layer becomes an OpenVR overlay,
     curved ones through overlay curvature, and each handle, ray and
     cursor becomes a small overlay of its own; there is no projection
     layer, so no environment. The front end reads the trigger and grip
     and feeds a hand in as a pointer only while it points at Manatee;
     the other buttons stay with the game ([overlay.md](overlay.md)).
5. `App::presented` tells mpv a frame reached the display.

The desktop loop sleeps on events when nothing moves. mpv wakes it when a
frame is due, and `MainQueue::post` wakes it when a worker finishes, so
paused playback and an idle browser cost almost nothing. The XR loop is
paced by `xrWaitFrame`.

Layers and overlay shapes are placed in the app's world. Just before the
frame goes out, `buildScene` moves them by the stabiliser's offset into
the runtime's space; pointer rays come in the other way.

## Color

All render targets are sRGB textures (`GL_SRGB8_ALPHA8`), so shaders write
linear light and the GPU encodes. mpv gets `target-trc=linear` and
`dither-depth=no` for the same reason, and tone maps HDR to a 203 nit SDR
target. UI colors are given in sRGB and converted in the shader; panels use
premultiplied alpha. Blending happens in linear light, where a little
transparency lets a lot of the picture show through, so panels are opaque.

## Graphics

One GL code path that only uses calls common to GLES 3.0 and desktop GL 3.3
core (plus `glTexStorage2D`). Shaders get a `#version 300 es` or `#version 330
core` header at build time. `--gles` runs the desktop on a GLES 3.2 context to
check that path.

In XR mode the context comes from EGL and binds through `XR_MNDX_egl_enable`
(`platform/xr/egl_binding.cpp`). The binding sits behind
`XrGraphicsBinding`, so a Vulkan binding can replace it.

## Video

`VideoBackend` (`video/video_backend.h`) is the only thing the rest of the
code knows about playback. `MpvBackend` uses the libmpv OpenGL render API and
renders straight into the screen surface: in XR that is the swapchain image
the compositor samples, so a frame is decoded, converted once by mpv and
sampled once by the compositor. Frames render only when mpv says one is due
(`MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME=0`); when nothing changes the layer
keeps showing the last image with no copy.

### Presenting frames in XR

- **Release a frame late.** A content image (video, browser, panel) is
  released to the compositor at the start of the next XR frame, once a
  fence says the GPU has finished it (`SwapchainSurface::settle` waits if
  it has not). On the
  Steam Frame the GPU finished a 1080p video picture about 12 ms after the
  app had drawn it (headset idle, GPU at its lowest clocks), while the
  compositor samples the last released image at once. An image released
  before it was finished could be shown with its old content, a picture
  from three frames earlier, then the right one: the picture jumping back
  and forth. The runtime's GL to Vulkan sync is not relied on for that. Released a frame late, the GPU wait at release is 0.03 ms
  (median) and never above 8 ms. `MANATEE_XR_RELEASE=now` releases at
  once, to compare.
- **Each picture on the display frame nearest its time.** The XR front
  end tells mpv when a picture drawn now reaches the display
  (`predictedDisplayTime`, one frame later for the late release, mapped
  to `CLOCK_MONOTONIC` with `XR_KHR_convert_timespec_time`). mpv hands
  pictures over 0.1 s early (`video-timing-offset=0.1`) and
  `MpvBackend::frameReady` holds each one until the first display frame
  where its lateness (display time minus its time,
  `MPV_RENDER_PARAM_NEXT_FRAME_INFO`) reaches the start of a window one
  display period wide. mpv cannot hand a picture over before the one
  before it was due, so the window starts 3 ms above what that allows
  (latency minus one video frame), or at minus half a period, whichever is
  later. Near an edge of the window, timing noise would flip pictures
  between two display frames; after a picture near an edge, that edge
  moves 2 ms out. For 23.976 fps at 72 Hz every picture then shows for 3
  display frames, with a single 4 every 13.6 s (where film and display
  drift a frame apart). Before, the drift showed as half a second of 4, 2,
  4, 2 every 13.9 s. mpv's `target_time` is in nanoseconds since mpv
  0.37, although the API says microseconds; both are handled.
- **The real display rate.** SteamVR on the Steam Frame reports 120 Hz
  through `XR_FB_display_refresh_rate` and then runs the session at 72 Hz
  without a change event. The front end follows `predictedDisplayPeriod`
  (30 frames in a row off by more than 0.5 Hz) and tells mpv the measured
  rate; after that it no longer asks for rates from the offered list.

Hardware decode can be set with `--hwdec` or `video.hwdec` in the settings
file, which turns the decode policy below off. Without either, the default
is `v4l2m2m-copy,auto-safe` when a V4L2 decoder node (`/dev/video-dec0`)
is there, else `auto-safe` (`video/decode_policy.h`). The policy:

- mpv tries the hardware first. When the hardware cannot take a stream
  (AV1 on the Steam Frame, a busy or failing decoder), mpv falls back to
  software on its own; the patched libavcodec makes those cases fail with
  an error instead of a wrong picture or a hang.
- A failure sends only that file to software. Failures are counted by
  codec and bit depth class (`hevc/deep`): after three files of a class
  fail in a row, an `on_preloaded` hook sets `file-local-options/hwdec=no`
  for the class's later files this session, so they start in software. A
  file that shows hardware pictures to its end (or until the next file
  loads) with no hardware error resets the count. One failure can be a
  one-off, such as a V4L2 capture buffer request that fails once. The same
  hook applies the audio and subtitle choice (see Audio and subtitle
  choice).
- With V4L2 first, streams known to have more than 8 bits (from the codec
  profile, or the bit depth Jellyfin reports) start in software, except
  10-bit HEVC when the Q10C converter works. 12-bit always starts in
  software.
- If the hardware hands over 8-bit pictures for a 10-bit profile, the file
  is moved to software at once, and so is the class for the rest of the
  session: the decoder's output formats do not change between files.
- If the hardware fails in the middle of a file, mpv's software decoder
  starts at the next packet and has no reference pictures until the next
  keyframe: H.264 freezes, HEVC shows broken pictures. The app then seeks
  (exact) to where the first error came, so software decodes again from
  the keyframe before it. Playback pauses at the same position for the
  time that takes.

The aarch64 bundle carries libavcodec rebuilt from the FFmpeg release
Debian ships, with the V4L2 fixes in `patches/ffmpeg/` (each patch says
what it fixes): capture formats come from the driver's list, the decoder
can be flushed (end of file, seek), no wait is unbounded, capture buffers
are made after the stream's format is known, pictures the driver fails go
back to it, HDR10 transfer and metadata reach the frames, 10-bit pictures
come out as P010, an HEVC keyframe keeps its own parameter sets, and frames
carry the visible size from the driver's compose rectangle, not the padded
one. `MANATEE_V4L2_FAIL_AFTER=N` makes the decoder fail after N frames, for
testing the move to software.

### 10-bit on the Steam Frame

The Iris decoder gives a 10-bit stream only as Q10C, its UBWC-compressed
TP10, which the CPU cannot read. When a driver offers P010 for a 10-bit
stream, libavcodec takes it as it is. Otherwise libavcodec takes Q10C and
hands each picture to `libmanatee_q10c.so` (`video/q10c/`, loaded with
`dlopen`), which converts it on the GPU and returns P010 in host memory
that the frame then owns. mpv sees ordinary P010 frames, so its tone
mapping, subtitles and timing are unchanged.

The converter has its own Vulkan instance and device on the same GPU, no
window. It imports each capture buffer once (`VIDIOC_EXPBUF`, a dmabuf),
binds each plane as a compressed 32-bit "carrier" image, fetches the
carrier's texture descriptor through `VK_EXT_descriptor_buffer`, and
rewrites its format and width into Turnip's TP10 formats; a compute pass
then reads the samples and writes P010 words into a pooled buffer of
cached host memory. A texture reads at most 2^24 samples right, so planes
go in bands of rows. The method is FramePlayerX's (see `NOTICE`).

Libavcodec holds the conversion in the frame's buffer, not in the capture
buffer, which goes straight back to the driver: on this driver capture
buffers are also the reference pictures. A 4K picture takes about 3 to 4.5
ms on the GPU, and the whole path runs at about 200 fps.

Guards, any of which leaves 10-bit HEVC in software for the process: the
GPU must be Turnip (Mesa 25 or later) with descriptor buffers, buffer
addresses, DRM modifiers and dmabuf import, 64-byte texture descriptors
and compressed 32-bit images; a check at start lays out the measured
1080p picture and requires the descriptor fields and plane sizes to be as
expected; every capture buffer's size must match the Q10C layout; the
first five pictures of each decoder must look like pictures (neighbouring
samples close, not noise); and any Vulkan error (device lost, a fence
that does not signal in 2 s) turns the converter off. A failed conversion
fails the decode, mpv moves to software, and the decode policy counts it
as a `hevc/deep` failure (three in a row keep it in software for the
session). `MANATEE_Q10C=0` turns it off.

The app asks the same library whether it works (on a background thread at
start, about 20 ms) and only then lets 10-bit HEVC go to the hardware.

A zero-copy path would skip the copy in mpv's upload: export the P010
planes as Vulkan memory, import them into the app's GL context with
`GL_EXT_memory_object_fd`, and give mpv a custom hwdec that wraps them as
textures. The copy path costs about 19% of a core at 4K, so this is not
built.

### 3D and 180/360 video

`video/video_layout.*` describes how a frame holds its picture: the
projection (flat, 180 or 360 degrees equirectangular), the packing (one
picture, side by side, top and bottom), whether flat 3D halves are
squeezed, and whether the right eye comes first. All of it is pure
functions. `resolveLayout` takes the first of these that says something:

1. the viewer's pick for this file (`track_prefs`, keyed `file/<id>`, not
   by show, since one show can mix kinds);
2. the file's 3D mark, from mpv's `video-params/stereo-in` (Matroska
   StereoMode, MP4 `st3d`). It gives the packing only; the projection then
   comes from the name;
3. the name (the file's, also for a Jellyfin item). 180 and 360 count only
   beside a packing or VR mark, and film marks such as HSBS never make a
   title with 180 in it a sphere. A name that only speaks of VR
   ("studiovr", "oculusrift") counts when the frame has a sphere's shape:
   2:1 is 180 side by side, 1:2 is 180 top and bottom, square is 360 top
   and bottom. YouTube titles are not read.

mpv has no property for the spherical metadata (MP4 `sv3d`, Matroska
Projection), so it is not used, and neither is 3D marked only in the H.264
stream (frame packing SEI): mpv reports those files as plain. Names that
say fisheye stay flat.

Squeezed or full is a guess from the frame's shape when the name does not
say: side by side counts as full from 2.6:1, top and bottom up to 1.25:1.
Some Matroska writers give one eye's size as the frame's; `eyeAspect`
corrects shapes no film has.

mpv always draws the whole frame. For flat 3D, `setFrameLayout` labels
the frames with mpv's `format` filter, which converts nothing and lets
hardware frames pass. mpv then draws subtitles once per eye, and for
squeezed files at the unpacked shape, so letters keep theirs.

Drawing:

- Flat 3D in XR: two quad or cylinder layers on one swapchain, each
  visible to one eye with its part as the image rectangle. The surface
  holds up to 3840 px across per eye, 2560 for squeezed files. Where the
  app draws the screen (the desktop, a runtime without cylinders), the
  surface shader reads one eye's part.
- 180 and 360: `SceneRenderer::drawSphere`, one full-screen pass at
  infinity in place of the environment, from a plain texture at the
  video's own size (up to `GL_MAX_TEXTURE_SIZE`). The desktop's texture
  has mipmaps, with the level taken from the angle a pixel covers, so there
  is no line at the back. The headset's has none: spread that wide, even
  an 8K video has about one pixel per display pixel. Past the edge of a
  180 degree picture it is black.
- `eyePixels` leaves 2 px at the split, and the shaders clamp by the
  filter's reach, so neither eye sees the other's picture.
- Colour needs nothing extra: the texture is sRGB like every other
  surface, so reads give linear light.

`SphereView` (`scene/sphere_view.*`) holds the way the video faces and
the place of the panels, at the height of the head. The video turns only
on Recenter. The controls come in front when they open and then hold
still; a subtitle stays put until the head turns 25 degrees from it.
Subtitles come from mpv's `sub-text` onto a panel of their own, with
mpv's own drawing off, so picture subtitles do not show there.

`SurfaceFactory::supportsImmersive` is false in overlay mode: mpv draws
the frame aside and the left eye's part is copied to the screen.

### Calls into mpv

The render context runs with `MPV_RENDER_PARAM_ADVANCED_CONTROL`, so the
render thread must never make a synchronous mpv call: the core can be
waiting on that thread (hardware decoder setup does), and a
`mpv_get_property` or `mpv_set_property` from it then blocks for good.
Statistics are observed properties, cached as they change, and every
property write is `mpv_set_property_async`. `MANATEE_MPV_LOG=v` (or
`debug`) passes more of mpv's log through.

## The screen

`scene/screen.*` holds the placement (`ScreenPlacement`: center, width,
curved, roll) in anchor space. The anchor is a level pose: the head's
position and yaw at the last recenter (Pinned adds the head's pitch, see
Follow, lock and pinned). Recenter eases the anchor to the
current head, so the screen glides back in front. Grabbing keeps the
grabbed point under the ray at the distance it had at the press, however
the hand moves or turns; only pushing and pulling (stick, wheel) change
that distance, and they scale it exponentially.
Corners resize about the center with the aspect kept.

The width in view stays between 30 and 100 degrees, as a flat screen of
that width at that distance from the viewer would be
(`ScreenManipulator::kMinAngle`, `kMaxAngle`, `clampWidth`). The
panels keep their angular size, so the smallest is what the controls
need to fit over the picture (they are about 24 degrees wide); the
largest keeps the bottom of a 16:9 picture 34 degrees below its middle,
so what hangs under it stays in reach. Resizes and moves clamp inside
the manipulator; a push away grows the screen at the smallest size, a
pull in shrinks it at the largest. The app clamps the target placement
each frame too (`ScreenPlacement::clampSize`), which covers scripts,
Reset screen and anything else, and loading clamps a saved placement.
The fixed limits (0.3 to 40 m wide, 0.5 to 30 m away) still hold.

The screen's orientation is never stored or carried over from the hand:
`faceViewer(center - viewer, roll)` works it out each time from the
center and the viewer (yaw and pitch toward the viewer, the sideways axis
level), then turns it by the roll in its own plane. So the screen always
faces the viewer exactly and cannot pick up a slight tilt, however long
the drag. The viewer (`ScreenPlacement::viewer`, anchor space, not saved)
is the head as it is during a move and its settle, not the anchor's
origin: the head is seldom there (a lean, a pinned home off to one side),
and facing the origin turned the screen a little away from the eyes. The
screen shown eases its center, width, roll and viewer toward the target
(`easeShown`) and works its orientation out from those, so it faces the
head where it is drawn rather than catching up on its own. The head
both front ends report is the point midway between the eyes
(`eyeCenter`), not the runtime's head origin: in overlay mode the HMD
device pose plus the midpoint of `GetEyeToHeadTransform` for each eye,
in XR mode the VIEW space plus the midpoint of the two views located in
it. A head origin off that point (on a sensor, say) turned the screen
toward one eye. Each logs the eye offsets once at start (`overlay: eyes
at ...`, `xr: eyes at ...`) and again if they change. Settings
from before saved a quaternion (`screen.qx` to `.qw`); loading drops it
and works the orientation out again. The roll changes only through the
turn rings (see Corner handles), in 15 degree steps, and is saved as
`screen.roll`. The placement's width is the screen's width for a picture wider
than it is tall. A portrait picture (a phone held upright, mirrored over
AirPlay, or a phone video) keeps the height a 16:9 screen of that width
would have and narrows, so it never grows taller than the room; turning the
phone changes the picture's size and the screen follows. Placement and subtitle settings save to
`$XDG_CONFIG_HOME/manatee/settings.conf` a second after a change.

Curved screens use `XR_KHR_composition_layer_cylinder` where the runtime has
it (the Steam Frame lists it, although the Khronos inventory says no).
Otherwise the screen is a
mesh in the projection layer, drawn from a plain texture instead of a
swapchain. `SurfaceFactory::createSurface(..., sampled)` picks which.

## UI foundation

The UI is built to carry the later library browser, not just the player bar.

- `ui::Node`: a tree with flex-style layout (`Axis::Row`, `Column`, `Stack`,
  padding, gap, grow, align, justify, fixed sizes). Frames are absolute panel
  pixels after `layout()`.
- Theme (`ui/theme.*`): colors, sizes and spacing in one place. The
  accent is one of nine options (Iris, the default, Glacier, Lagoon, Sage,
  Honey, Coral, Rose, Orchid, Silver), soft light tones that read on the
  near-black pages and in a dim room; none is a pure primary. Its shades
  come from the base color (`deriveAccent`): pressed (18% darker), dim
  (45% toward the page), a surface tint (the base 20% over the popup
  color) and the text on it (dark or white, whichever contrasts more; dark
  on every option, at least 4.5:1, checked by the tests). `setAccent`
  changes it at run time; widgets read the theme when they draw, labels in
  the accent set `accentColor`, and the app redraws every panel. Saved as
  `ui.accent`.
- Widgets (`ui/widgets.h`): `Box`, `Label`, `Button` (round, pill),
  `Tile`, `ListItem`, `Row` and `Group` (grouped lists), `ScrollList`
  (clips, scrolls to keep focus in view), `ScrubBar`. Icons are drawn
  from shapes (`drawIcon`), no image files. The tokens, the widgets and
  their hover, focus and press states are in [ui.md](ui.md).
- `ui::Panel`: a tree with a fixed pixel size drawn into its own surface,
  redrawn only when `dirty`. Each panel is one compositor layer.
- Text: FreeType rasterizes at the exact pixel size with quarter-pixel
  positions, HarfBuzz shapes (with tabular figures), glyphs share one R8
  atlas.
- Animation: `Smoothed` (exponential chase, safe to retarget) and `Tween`
  (eased, fixed length). Nodes animate hover, focus and press, and a
  short pulse after a click or the confirm key (`Node::trigger`).
- Focus: `FocusManager` moves focus by direction across several panels at
  once; each panel maps into a shared plane (screen-local meters). Explicit
  `navNext` links override geometry. A modal scope (the track picker) keeps
  focus inside until it closes. Focus shows only after the stick or keys
  moved it: a pointer click focuses what it lands on without showing it
  (`setPointerFocus`), so a pressed button does not stay lit; the next
  stick step shows it again.
- Pointers: `PointerRouter` per pointer gives hover, press, click and
  finger scrolling (see Pointer model).
- Panel size in the world follows the screen distance so UI keeps the same
  angular size (32 px per degree for the player's panels, 26 for the
  comments panel).

Back always closes the topmost thing: the picker, then the comments
panel, then the controls, then the Up Next card; with nothing open it
leaves playback. With focus in the comments panel, Back first leaves a
thread's replies, then hands focus back to the player (see Comments
beside the screen).

## Input

`InputFrame` carries up to three pointers (left, right, mouse), each with a
ray, select, grab, thumbstick and push, plus nav keys and a nav stick. The
app turns the stick into repeating key presses, so stick and arrow keys behave the
same. XR bindings exist for the Valve Frame controller
(`/interaction_profiles/valve/frame_controller_valve`, only when
`XR_VALVE_frame_controller_interaction` is listed), Index, Touch, the KHR
simple controller and hands (`XR_EXT_hand_interaction`: pinch selects, grasp
grabs). `InputFrame::text` carries typed characters from a desktop keyboard
while a text field wants them.

While the player controls are hidden or still fading in, Accept only brings
them up (or takes the Up Next card); the next press acts on the focused
button.

Either hand alone is enough: trigger, squeeze, stick (and its click) and
two buttons, Back and Menu. Tap and hold come from `TapHold`
(`input/gestures.h`), so one button does two things without a modifier.

On the Frame the two controllers mirror each other: the left d-pad sits
where the right face buttons do, and the view button where the menu
button does. Each button does the same on both hands, so either one alone
does everything. The sticks navigate; the d-pad does not. X and d-pad
right do nothing yet. If the runtime refuses the right Y button (Valve's
input page leaves it out), the profile goes in again without it and Menu
stays on d-pad up.

| Action | Frame | Index | Touch | Desktop |
|---|---|---|---|---|
| Select | trigger | trigger | trigger | left mouse |
| Accept the focused item | A, d-pad down, or trigger with the ray on nothing | right A, same | A, same | Enter |
| Grab screen | squeeze | squeeze force | squeeze | middle mouse, G, or drag the picture |
| Push / pull, resize | stick up/down, left/right while grabbing | same | same | wheel or W/S while grabbing |
| Navigate | sticks | sticks | sticks | arrows, gamepad |
| Back | B, d-pad left | right B, left A | B, Y | Esc, Backspace |
| Controls (quick bar while browsing) | Y, d-pad up | left B | menu | Tab, M |
| Ray tilt on or off | either bumper | | | T |
| Play/pause | tap a stick | tap a stick | tap a stick | Space |
| Recenter | hold a stick down 0.6 s | same | same | R |

Hands have pinch (select) and grasp (grab) only. While a hand is tracked, a
small dock with Back and Menu shows under the lower left corner of the
screen; it shows only for a hand the runtime tracks (a pointer with the
hand interaction profile and a valid aim pose), never for controllers.
Pinch and drag scrolls like the trigger.

Ray tilt (`RayTilt`, off by default) turns controller rays up 30 degrees
about the controller's own X axis, so a hand resting in the lap points at
the screen. It works in any mode and never touches hand or mouse rays. A
bumper, T on a desktop or the Settings page turns it on or off; a short
notice over the top of the screen says which ("Ray tilt on"), and the
angle eases in over about a quarter second so the ray does not jump. It
is remembered (`ray.tilt`). Controller and hand rays then go through 1
euro filters, the direction (`RayFilter`) and the origin
(`PointFilter`): steady when the hand is still, no lag when it moves.
All the smoothing numbers sit in `smoothing::` in `input/gestures.h`,
and all of it is time based, so it feels the same at 72 and 120 Hz.

Click stability: for 0.15 s after a trigger press the ray stays where it
was at the press, unless the hand turns more than 2 degrees, so pulling
the trigger does not nudge a slider or start a drag (SteamVR's own panels
do the same).

During a drag (move, resize or turn) the hit test follows the ray at
once, but the screen shown eases after it with a 25 ms time constant
(about 75 ms to come within 5%), and keeps that quick ease for 0.3 s
after the release, so it lands on the target; then the slower ease used
for other moves (recenter, Reset screen) takes over again.

### Pointer model

The sticks (arrows on a desktop) are the main way around: they always move focus, with
or without a ray, and the view scrolls to keep focus in sight.

The ray points; it never scrolls anything by itself and never moves focus
by hovering:

- Hover: the item under the ray shows a hover state (a faint fill on
  buttons and keys, a thin ring on cards), apart from focus (solid white).
  Nothing moves. Hover goes when the cursor fades (1.6 s without moving).
- Click: a trigger press and release that turns less than 1.5 degrees.
  It focuses the item (without scrolling) and activates it.
- Drag: a press that turns further is a drag and never clicks. It scrolls
  the deepest list under the press point that scrolls along the axis of
  the first movement (rows sideways, pages and grids up and down), one to
  one with the hit point like a finger on a touch screen, with up to
  140 px of give past an end. On release the list coasts at the speed of
  the last moments (falling to 37% in 0.33 s) and eases back inside if it
  ran past an end (`ui::DragScroll`). Panels (the track picker) work the
  same way.
- Widgets that take drags themselves (the scrub bar, `wantsDrag`) get
  the press and its moves directly: a press seeks there, a drag scrubs.
  Corner handles resize on press and drag; select-drag on the picture
  moves the screen during playback.
- Stick after ray: the first directional step after the ray moved starts
  from the item under the ray (focus jumps there, then moves), else from
  the focused item.
- A controller trigger pointed at nothing accepts the focused item.

The wheel still scrolls what is under the mouse.

### Corner handles

Each corner has two handles, both outside the picture, so the picture's
own corners stay clickable: inside the picture the picture always wins
(`ScreenGeometry::handleAt`). The resize zone starts at the corner and
reaches 0.9 zone sizes out (and a zone size along both edges, outside);
the turn zone is a band beyond it, out to 2.1 zone sizes. A zone size is
7% of the screen's distance, 6 to 60 cm, and at most 30% of the screen's
shorter side.

A bracket just outside each corner marks the resize handle: two arms
and a quarter circle round the corner (`OverlayShape::Kind::Arc`), in
the look of SteamVR's own panels. A thin arc round the corner, in the
middle of its band, is the turn handle. The brackets fade in (0.2 s,
eased) while a pointer moves on the screen or drags it, and out after it
rests; an arc shows only while the ray is on its corner's bracket or on
the arc. At rest they are grey and partly clear; the handle under the
ray eases to solid white and grows a little (40% thicker, 15% longer),
from its bend, so the bend does not shift. A handle keeps its hot state until the ray leaves a zone a quarter
larger (no flicker for a shaking hand on the edge). A resize hits the
surface as it was at the press, so a curved screen's radius (which can
follow its width) does not feed back into the resize.

### Grab bar

A pill centred under the screen (`App::grabBar`), as SteamVR's panels
have: a fifth of the screen's width (at least 6% of its distance), in
the same grey as the brackets, white and a little larger under the ray.
It shows with the brackets. A press on it (select or squeeze) starts the
same move as squeezing the screen. It takes the ray in a band round it
(1.2% of the distance), and what hangs under the screen starts 34 px
lower to leave it room.

Dragging a ring turns the screen in its own plane as the ray goes round
the screen's center (`ScreenManipulator::updateRotate`), snapped to 15
degree steps, with anything within 10 degrees of level taken as level.
Each step shows the angle over the screen ("15°", "Level") and, on a
controller, plays a faint tick (amplitude 0.1 for 6 ms; `SceneFrame::haptics`, an OpenXR
vibration action on each hand's haptic output). A double press on a ring
(two presses within 0.45 s, the first without a turn) levels the
screen.

### Overlay in XR

The XR compositor draws layers in the order submitted. Rays, cursors and
handles used to go into a second projection layer, which panels and the
screen (quad and cylinder layers) covered on the headset. Now
`overlayCards` (`scene/overlay_cards.*`) turns each overlay shape into a
card: a quad in the world holding the shape (a ray turned about its axis
to face the point between the eyes; a cursor on the surface; the two arms
of a corner handle together). The XR front end draws the cards into cells
of one 512 px texture each frame they show and submits them as quad
layers after all others: on top, at their true depth in both eyes. Rays
and cursors come before handles, and cards past the runtime's layer limit
(16 on the Steam Frame) are left out, handles first; a card with no room
left in the texture is left out without stopping the rest. A turn arc's
card covers the arc alone, beyond the corner: a card round its whole
circle would lie over a quarter of the picture.

## Panels

`app/panel_host.*` holds the panels shown as their own layers: player
controls, quick bar, track picker, Up Next, the hand dock, the tracking
badge and the notice (a short line over the top of the screen that fades
after 1.6 s, `App::showNotice`). Each `HostedPanel` has a
surface, a world placement, an optional box (hits outside it pass through)
and flags the app sets each frame: shown (a layer), focusable (a focus
scope), interactive (takes pointer hits), modal. `App::layoutPanels` places
them; the host turns them into layers, focus scopes and hit tests.

The controls panel has 190 px of transparent room above the bar for scrub
previews; only the box takes hits. The panels hang on the screen's
geometry but keep their angular size; `layoutPanels` puts the controls
under the screen when the picture is narrower than 1.2 times their
width, and no lower than 22 degrees below the screen's middle on a tall
one (ui.md, Player panels). The quick bar, dock, Quit and badge always
hang under the screen's bottom edge, below the grab bar. Dock and Quit
use one rule (`underCornerEdge`, `scene/side_panel.h`), so they mirror
each other: the outer edge of each box is flush with its edge of the
screen, or further out to clear the quick bar. The panels at the
corners take their scale from their own distance to the head (a big
flat screen's corners lie far off) and turn to face it; on a curved
screen they sit on the cylinder at their arc length, since a flat
offset would put them off its ends.

Reset screen (`App::resetScreen`) sets the placement to the default
(keeping curved) and recenters the anchor, so the shown placement and the
anchor ease there together. It keeps a copy of the placement and of the
`ScreenAnchor` for six seconds; Undo (`undoResetScreen`) puts both back
(`ScreenAnchor::restore`: the room eases back, a world-placed anchor
glides back, a pinned one is back at once and the shown placement starts
where the screen shows, seen from the restored anchor, so it glides
too).

### Comments beside the screen

While a YouTube video plays (an item with a YouTube id, streamed or
downloaded) the controls show a Comments button right of the subtitle
button. It opens the video's comments in a panel of their own
(`browse/youtube_comments.*`, `CommentsPanel`), so the video keeps its
size and keeps playing. The panel is 640x1040 px and uses the same rows
and loading as the comments page (`CommentRow`, `CommentsFeed`): Top and
Newest, the picture, name, time, likes, pinned line, the creator's heart
(on a line of its own, the rows being narrower), text cut after four
lines with Read more, "N replies", more comments as the list nears its
end, and offline the page kept with a download with its note. Replies
open in place under a row that leads back ("Replies to @name"); the
comments below keep their scroll and focus. Errors and "No comments yet"
show as the list's status line, as on the page.

Placement (`scene/side_panel.*`, `fitSidePanel`), recomputed every frame
from the screen's geometry:

- Beside: hinged 28 px (at the panel's density) right of the screen's
  right edge, along the surface there (past the bend of a curved
  screen), turned about the screen's own up axis to face the viewer (the
  anchor's position, so it does not swivel as the head moves). Its
  center is level with the screen's. It is as tall as the screen at
  0.8 to 1.5 times the UI density (26 px per degree at the screen's
  distance), so text stays readable on a small screen and never grows
  huge on a large one.
- Over: if the panel's center would sit more than 45 degrees from the
  screen's center as seen from the viewer, it first shrinks (down to
  0.8 times the density) to stay inside that angle; if it still cannot,
  it goes over the right part of the screen instead, at the standard
  density, level with the screen's center where it fits, above the
  controls, its center no more than 32 degrees from the screen's center,
  turned to face the viewer and lifted clear of the surface. Its box
  is then 86% opaque, so the picture shows through a little (blending is
  in linear light: more would hurt the text). It goes back beside under
  41 degrees, so it does not flip at the edge. The default flat 16:9
  screen (2.8 m at 2.4 m) has it beside at 41 degrees; the same screen
  curved, and a 12.5 m screen at 9 m, shrink it a little to stay at 45;
  that one curved and flat screens wider than about 74 degrees of view
  have it over.
- It hangs on the screen's geometry, not on the world: grabbing,
  resizing, turning, Recenter, Follow's glide and Pinned's moves take it
  with the screen. A screen overhead keeps it beside, in the screen's own
  frame (to its right as the picture is seen, turned toward the pillow),
  since that is where the screen is read from.
- It is added before the controls, so over the screen the controls lie
  on top of it.

Input:

- The pointer hovers, clicks and drags it like any panel; the wheel
  scrolls the list under it. A pointer on it does not keep the controls
  up.
- The Comments button opens it and focus moves to the first comment
  when it arrives (if focus is still on the button). Right from the
  Comments button enters the panel at the first comment in view.
- With focus in the panel, the stick moves only within it (up from the
  first comment reaches the sort in use); left past its edge goes to the
  Comments button. Accept acts on the focused comment even while the
  controls are hidden. Reading does not keep the controls up: they hide
  after 4 s as usual and the panel stays.
- Back with focus in the panel: out of a thread's replies, else focus
  goes to the Comments button (the controls show). Back with focus on
  the player closes the panel (after the picker, before the controls).

The panel stays while the video ends and closes when playback stops.
Closed by Back or by playback stopping, it opens again (without taking
focus) when the next YouTube video starts this session; closed with the
Comments button or its own close button, it stays closed. Opened again
for the same video it shows what it showed, without asking YouTube
again.

## Library and browsing

### Where the browser lives

The browser is one 1920x1080 `ui::Panel` drawn into its own surface and
shown on the big screen: the same grabbable, resizable, curvable screen as
the video. While browsing the screen keeps a 16:9 shape; when playback
starts the screen layer switches to the video surface and takes the video's
shape. Back from playback returns to the page that started it.

Keeping the browser on the screen means one thing to place in the room, the
same grab, resize, turn and curve for both, and text that stays at the
size the viewer chose. A separate floating browser panel was the
alternative; it would need its own placement and would compete with the
video for the same spot.

The browser fades to black while a stream opens (a spinner shows), and the
video replaces it on its first frame. If the stream fails, the page comes
back. The quick bar (environments, passthrough, brightness, night,
curve, placement, plane mode, Reset screen) opens with Menu while browsing.

### Screens

`browse/browser.*` keeps a stack of `Screen`s; each builds its own node tree
under a screen root. Push slides the new page in from the right and fades
it in (0.26 s, ease out); back reverses it. Back always pops one level: a
popup, the Quick Connect step, the page. At the root it does nothing.

Two more moves keep episode browsing from piling up pages:

- Replace: picking another episode in an episode page's row swaps the
  page for that episode's (`replaceTop`). Back from a chain of episode
  pages takes one press, to where the first one was opened.
- Back to: Show on an episode page goes back to the show page if one is
  below in the stack (`backTo` drops every page above it at once) and
  focuses the episode there; otherwise it pushes a show page opened on
  the episode's season with the episode focused.

So the stack under a page never holds the same show twice in a row, and
it holds at most home, an episode page, the show and one more episode page
for any one show.

| Screen | File | Contents |
|---|---|---|
| Welcome | `start.cpp` | first run only (no session, no downloads, nothing played): the name, one line on what it is, and four choice cards: Sign in to Jellyfin, Play files on this headset, Paste a media URL, Mirror an iPhone (when UxPlay is there). Picking one sets `welcome.seen`, swaps the page for home and opens the choice over it |
| Files | `files_screen.cpp` | places on the left (the Videos folder in the home folder, then each microSD card and USB drive from the mount table, `media/local_files.*`), the open folder on the right: folders, then video files by name with their size. A folder opens in place and back goes up; a file plays with no server (`playFile`; a `web:file:` id, so its position is kept locally). Under the places, a still from the middle of the video pointed at, with its length, picture size and whole name (see Stills of local files) |
| AirPlay | `start.cpp` | turns AirPlay on and says how to mirror from Control Center, with the receiver's state; Turn off |
| Home | `home_screen.cpp` | tab bar (search, home, libraries, YouTube, requests, downloads, files, offline, sign in when signed out, settings); signed out, the same choice cards as the welcome page under "Watch something", then any downloads; signed in, a hero over a featured backdrop, rows: Continue Watching, Next Up, Recently Added, one per library ending in "See all", then Seerr's Trending, Popular Movies, Popular Shows, Upcoming |
| Library | `library_screen.cpp` | 8-column poster grid, pills for sort, genre, decade and watched state, and Audio and Subtitles for the library's default languages (popup lists) |
| Detail | `detail_screen.cpp` | the hero: backdrop, logo or title, a line of facts, ratings and picture and sound badges, tagline, synopsis, Play/Resume with progress, Start over, Watched, Download, and beside them who stars in it and who directed or created it; then rows: seasons and episodes (shows), trailers and extras, chapters, cast and crew, the rest of the box set, More Like This, Recommended (Seerr); then About: facts in columns, languages, picture and sound, links as QR codes, tags (see Detail and person pages) |
| Episode | `detail_screen.cpp` | the detail page for one episode: the show's backdrop and logo, "S1 E6" and the episode title, air date, runtime and when it would end, synopsis, Resume/Play (focused), Start over, Watched, Download, Show; then the season's episodes with this one ringed in the accent colour, chapters, cast with guest stars and crew, About |
| Person | `person_screen.cpp` | photo, name, what they are known for and their age, birth date and place (and death), biography, IMDb and TMDB codes; In Your Library (their titles newest first, with their part in each); with Seerr, More from them (the rest of their work, a plus on what can be requested) |
| Search | `search_screen.cpp` | text field and on-screen keyboard, results grid updating 0.3 s after typing stops; library and Seerr results in one grid |
| Sign-in | `signin_screen.cpp` | server address with the keyboard (Advanced: a local address and Find; YouTube, which needs no server), then a Quick Connect code and polling |
| Downloads | `downloads_screen.cpp` | by the title, how many finished in the background since the app last ran; storage bar and location, pause or resume all, remove watched, Paste media URL, the queue with progress, downloaded movies, shows and web videos by size; a show opens its own list by season, a YouTube video its page |
| YouTube | `youtube_screen.cpp` | bar (search, YouTube, Sign in when signed out of YouTube, Paste URL, Downloads, Jellyfin when signed out, Settings), a notice while yt-dlp or Deno is missing, a notice when YouTube signed the account out, hero over the video's picture, rows: Continue watching, then signed in Home, Subscriptions, Watch Later, Playlists and History (each ending in See all), Downloaded, Watched, Channels (subscriptions first); offline ("Downloads only"): Continue watching, Recently added, a row per channel |
| YouTube sign-in | `youtube_signin_screen.cpp` | the address Google gives and a QR code of it, the code in large type, the wait (or why it ended), New code, Cancel; goes back once approved |
| YouTube feed, playlist | `youtube_feed_screen.cpp` | one of the account's feeds, or a playlist's title, channel and count, as a four-column grid of video (or playlist) cards, more as it scrolls |
| YouTube search | `youtube_search_screen.cpp` | the search page's keyboard and field, videos and channels as a two-column grid of video cards, more as it scrolls; offline it searches the downloads |
| Video | `youtube_video_screen.cpp` | the video's picture behind, title, channel picture, name and subscribers, views, date, length, description, Play or Resume (progress), Start over, Download (a size list, then the download state), Channel, Comments with the count (offline: only when kept with the download), why Play failed with Get or Update yt-dlp, related videos (offline: the channel's other downloads) |
| Comments | `youtube_comments_screen.cpp` | left: the video's picture, the count, its title, Top and Newest; right: the comments with picture, name (the video's channel in the accent), time, pinned, likes, the creator's heart, text cut after 4 lines (picking the comment opens it in full, or opens the replies of a short one) and "N replies", which opens the same page for the thread with the comment on top; more load as the list nears its end; offline, the page kept with the download and a note. The rows and the loading are shared with the player's comments panel (`youtube_comments.*`) |
| Channel | `youtube_channel_screen.cpp` | banner, picture, name, handle, subscribers, number of videos, description, Latest, Popular and Oldest, a four-column grid of the channel's videos, more as it scrolls; offline its downloads |
| Requests | `requests_screen.cpp` | the user's Seerr requests, newest first, as a poster grid with the state under each title; refreshes every 15 s while open |
| Link Seerr | `seerr_link_screen.cpp` | Seerr address (guessed), Link, Skip and Advanced (local address); then working, a Quick Connect code to approve by hand, or an API key field |
| Server | `server_screen.cpp` | Jellyfin and Seerr: the address in use, main and local address fields, Save and Find; opened from Settings |
| Media URL | `media_url_screen.cpp` | an address from the clipboard or the keyboard, Paste, Play, Download; yt-dlp and Deno versions and Update yt-dlp (see youtube.md) |
| Settings | `settings_screen.cpp` | two columns that scroll together when the focus goes below the fold. Appearance: the accent as a row of filled circles, the current one checked. Screen: placement (Follow, Lock, Pinned), plane mode, ray tilt, environment. Server: the Jellyfin and Seerr address in use, Addresses (the Server page), Link for Seerr, the account and Sign out (two presses). Playback: each library's default audio and subtitles (the same popups as the library page's pills). YouTube: the account (picture, name, handle) with Sign in or Sign out (two presses), yt-dlp and Deno versions and Update, Blocked videos (Off, or Use Firefox cookies: `youtube.cookies`). Downloads: After closing, Off, On, or Finish on charger (the two settings `downloads.background` and `downloads.charger`) |

### Detail and person pages

The page shows at once from the item it was opened with, then from the
store, then from the server; nothing waits for Seerr. Each row is its own
request, sent once the item says it can have an answer: similar titles
(movies and shows), trailers and special features (skipped when the
item's counts say there are none), the box set (films with a TMDB
collection id: the server's box sets are listed and the one with that id
is used), and with Seerr linked ratings, recommendations and, for library
films, Seerr's view of the title (budget, takings, release dates,
original language; for shows the next episode's air date). Rows stay
hidden until they have something; similar titles leave out the film
itself and the box set's films. Every answer goes through the store like
the rest, so the next visit fills at once.

The line of facts reads year, rating, runtime, "Ends at" (now plus what
is left, on the system locale's 12 or 24 hour clock, kept current) and
genres; for shows the years, rating, network, Continuing or Ended, seasons
and episodes. The second line has the community rating, Rotten Tomatoes
critics and audience (Seerr's, else Jellyfin's critic rating) and IMDb,
then badges from the first media source: 4K or HD, Dolby Vision, HDR10+,
HDR10 or HLG, Dolby Atmos (or TrueHD, DTS), 5.1 or 7.1, SDH
(`media/item_facts.*`, which also names codecs, languages, dates, ages
and amounts of money). Chapters show as a row only when the server made
pictures of them; one starts the film at its time
(`BrowserHost::playFrom`). The IMDb and TMDB links are QR codes a phone
can open; selecting one opens it large with the address.

Any cast or crew card opens the person's page, with the title's backdrop
dimmed behind it. A library person comes from `/Items/{id}` (biography,
birth and death dates, birth place, provider ids); one from Seerr
(`tmdbp:` ids) from `/person/{id}`, and their library titles are found by
name. Their titles come from `/Items?personIds=` with People, read for
their part and then dropped. Seerr's `combined_credits` give the rest,
without what is already in the row above; a plus marks what can be
requested, and selecting it opens the title's page, where Request is.

Offline the pages show what the stored item holds (cast and crew, facts,
badges and languages from the download's streams) and leave out the rows;
a person's page shows what was stored when it was last seen, else the
name and picture from the cast list, and the downloads they are in.

Cards (`cards.*`) draw artwork, a focus ring, lift and shadow, and watched
state (YouTube pages use a video card: a 16:9 picture with its length in
the corner, two lines of title, the channel, then views and age; a channel
shows as a round picture in the same place): a check when played, a count of unplayed episodes on shows, a
progress bar when started. A small disc in the top left shows download
state (see below). Continue Watching and Next Up use the show's
landscape art rather than the episode still (servers can blur unwatched
stills to avoid spoilers).

Selecting a card opens its page everywhere: an episode in Continue
Watching, Next Up, Recently Added, search, the downloads view or a show's
episode row opens the episode page, with Resume focused, so two presses of
Accept still play it. Play/pause on a focused card plays it directly.
Back from the page returns to the card. When playback started from a
page ends or is left, the page comes back with fresh progress; if Up Next
moved on to later episodes, the episode page shows the last one played.

### UI pieces added for the browser

- `VirtualList` (`ui/collections.*`): a horizontal row or a vertical grid
  that builds nodes only for items near the visible range (2 items or grid
  rows beyond it), rebinding nodes that scroll out to items scrolling in.
  The focused item always stays built, so focus survives scrolling and data
  refreshes (`setCount` keeps nodes and binds them again).
- Scrolling containers implement `revealChild` (scroll focus into view) and
  `scrollBy` (wheel). `ScrollList` can rest the focused row at a fixed
  `anchor` and reveals the nearest node marked `revealTarget` (a whole row).
- `Label` wraps at spaces up to `maxLines` with an ellipsis
  (`ui/text.*`: shape once, break at HarfBuzz clusters).
- `ImageSlot` / `Image`: artwork from the texture cache, crop to fill or
  fit, fade-in when it arrives (none if it was already in memory).
- `Keyboard`, `Key`, `TextField` (`ui/keyboard.*`): keys are focusable
  nodes, so stick and ray both work. One QWERTY layout everywhere, as on
  the SteamOS keyboard: number row with Backspace at its right, letter
  rows staggered by the widths of Tab, Caps and Shift, Enter (Next or
  Done, in the accent colour) right of the home row, Shift on both sides
  (one character; Caps locks), and a bottom row of the number pad key,
  a wide space bar and Clear. Shift turns the number row into `!@#...`.
  The number pad key swaps the four key rows for large digits with `.`,
  `:`, `/` and `-`, for typing addresses. Shortcuts for the
  field (`http://`, `https://`, `:8096` or `:5055`) sit in a strip above
  the number row, so no key moves.

  The keys sit on a tray a shade lighter than the page, with the page's
  border and a radius of the keys' plus the tray's margin. A key's role
  (`KeyRole`) sets its look: characters are opaque raised keys with
  32 px text; actions (Shift, Caps, Backspace, the page switch, Space,
  Clear) are darker and outlined, with dim 23 px SemiBold words, so they
  recede; shortcuts are outlined pills; Enter is filled with the accent.
  Shift and Caps while on take the accent's surface tint, outline and
  icon color (Caps adds a bar under the word). Hover lightens a key and
  brightens an outline; a press sinks it 7% and lights it; focus is solid
  white and lifts it, as on every other button. Text fields share the
  tray's surface. Focus moves down to the key under the
  current one's center (`findNeighbor` scores the sideways distance to
  the candidate's span). A desktop keyboard types into the field too.

  SteamVR's own keyboard is not used: SteamVR 2.19 lists no OpenXR text
  input extension (its OpenXR runtime has none in its extension list), and
  its keyboard is only reachable through OpenVR's `IVROverlay`, which would
  mean a second connection to the runtime next to the OpenXR session.
- `NodeObserver`: focus and pointer routers drop pointers to nodes as they
  are destroyed, since virtual lists destroy nodes while scrolling.
- `Painter::gradient` for backdrop shading (hard edged so bands tile).

### Input on the browser

Stick and keys move focus geometrically across the page; rows scroll to
keep focus in view. The ray hit on the screen maps to browser pixels and
follows the pointer model below. Squeeze moves the screen; corners resize
it; a drag where nothing scrolls either way (the sign-in page) moves it too.

## Data

### Repository

`media/repository.h` is all the UI knows about data: home rows, item
details, seasons, episodes, next up, the next episode, library pages,
genres, search, a playable source, image requests, playback reports and
played state, and for downloads: start, pause, remove, state, the list,
storage and the online or offline mode. Answers come back on the main
thread through `MainQueue`. The app holds one `LibraryRepository`, which
answers from the server or from the downloads (see below).

A call can answer twice: first from the local store (`cached`, not
`final`), then fresh from the server (`final`). A failed refresh after a
cached answer arrives with `ok` clear and `cached` set, so screens keep
what they show. Screens refresh when `userDataVersion()` changes (after a
stop report or a watched toggle).

Detail and person pages have their own calls: `similar`, `extras`,
`collection`, `person`, `personItems`, and from Seerr `ratings`,
`recommended` and `personCredits`. Repositories without them never
answer, and the page leaves those parts out.

Search results are `SearchResult`s with a source (library or request); a
request service result carries its state in `item.request`.

`youtube()` gives the YouTube pages their own answers (see Videos by
address and YouTube); it exists with or without a Jellyfin session.

Request calls (`requestsLinked`, `canRequest`, `discover`, `requests`,
`requestAccess`, `requestView`, `request`) have defaults that do nothing,
so the offline repository needs no changes. Titles that are not in the
library have ids like `tmdb:movie:603` and `tmdb:tv:1399`; `item`,
`seasons` and `episodes` answer for them from Seerr, so the detail page
works the same for both.

### Jellyfin

`media/jellyfin_repository.*` implements the repository over HTTP:

- Six worker threads; home runs its requests in parallel (libraries,
  resume, next up, latest, then one row per library).
- Every answer is stored in SQLite (`media/cache_store.*`, one `entries`
  table keyed by query, values in the app's own model JSON, not the
  server's), so the next launch opens at once.
- `media/jellyfin_api.*`: JSON to model mapping and request paths, pure
  functions with unit tests.
- Requests use 3 s connect and 15 s total timeouts and abort when the
  repository is destroyed. Nothing on the main thread waits on the network:
  the UI comes up first and fills in.
- The client sends `Authorization: MediaBrowser Client="Manatee", ...`
  with `Device="Manatee (Steam Frame)"` on the headset build and
  `"Manatee (Linux)"` on the desktop one; the server shows that name in
  its device list and in the phone's cast menu.
- Sign-in: `probeServer` tries https, then http, then port 8096 when those
  were not typed, and keeps the address after redirects. Quick Connect
  (`/QuickConnect/Initiate`, poll `/QuickConnect/Connect` every 3 s,
  `/Users/AuthenticateWithQuickConnect`). The session is saved to
  `<config>/session.json` with mode 0600; `<config>/device-id` holds a
  random id for this install.

The local store and image cache live under `<cache>/<key>/`, where `<key>`
is the session's `storeKey` (`meta.db`, `images/`). It is fixed at
sign-in, a hash of the server Id and the user, so it never depends on the
address in use. Sessions saved before it existed keep the old name, a hash
of the main address and the user, and signing in again to the same
address and user picks that old name when its folder exists, so caches and
downloads carry on. Downloads, artwork, track choices and the sync queue
all live under that name.

### Two addresses

Jellyfin and Seerr each have a main address (often public, through a
relay) and an optional local one on the home network
(`media/server_address.*`). `ServerBase` holds both and which one is in
use; every request, artwork, stream, subtitle and download URL is built
from it when it is made, never stored whole.

A local address is used only once it answers as the same server: Jellyfin's
`/System/Info/Public` Id must match the one saved at sign-in (learnt from
the main address for development sessions), and for Seerr a fingerprint of
`/api/v1/settings/public` (its web push key, made per install, else title,
address and media server name) must match the one saved when it was
linked. These probes carry no credentials, so the token never goes to an
address that has not proved itself. Plain http is fine for the local one.

`AddressKeeper` tries the local address with a 400 ms budget at start, when
a request to the address in use gets no answer, when the default route
changes (looked at every 5 s), every 3 minutes while on the main address
and every 30 s while on the local one. At start the server check runs
against both at the same time and the first that answers decides, so a
dead local address adds nothing to start-up or to the offline decision
and a dead main one is not waited for when the local one works.

When the local address stops answering, requests move to the main one at
once and the failed request is sent again there. Running downloads stop
and start again on the other address, resuming with a range request. A
stream from the local address that stalls for 3 s tells the keeper; once
it has moved, the stream is opened again on the main address at the same
position as soon as mpv is short of data (buffering, an error, or less
than 8 s cached), with the same track choice; paused stays paused.

The sign-in step and the Link Seerr step have an Advanced button for the
local address; Find on the sign-in step fills it from Jellyfin's LAN
discovery (UDP broadcast "who is JellyfinServer?" to port 7359, 1.5 s).
The Server page (`browse/server_screen.cpp`, from Settings) shows which address
is in use (a house and "Local", or a globe and "Public") and edits all
four; Find there takes only a server with the same Id. A new main address
must answer as the same server before it is saved; local addresses are
saved as typed and used once they prove themselves.

### Artwork

1. A widget near the screen asks `TextureCache::get` every frame (from
   `animateSelf`), with an `ImageRequest` the repository built: a key with
   the artwork tag and size, a URL, headers. Widths come from a few buckets
   (`look::bucketWidth`) a little above the drawn size, and the server
   scales (`maxWidth`, `quality=90`).
2. `ImageLoader` (4 threads, newest request first): disk cache, else
   network (then written to disk), then decode (libjpeg-turbo, libpng,
   libwebp) to RGBA.
3. The result comes back through `MainQueue`; `TextureCache::update` uploads
   at most 4 ms worth per frame into sRGB textures with mipmaps.
4. Loads nobody asked for in 0.75 s are cancelled (the transfer aborts).
   A load that gave no picture is marked failed for 30 s
   (`TextureCache::failed`), so a page can show another picture instead
   (YouTube's large picture does not exist for every video).
   Textures stay up to 384 MB, least recently used out first. The disk
   cache is trimmed to 1 GB, oldest first, at startup.

### Stills of local files

The Files page shows one picture from the middle of the video under the
ray. The page shows the row the ray came to last, or the one the stick
went to, and keeps it when the ray leaves the list. Folders show nothing.

`StillCache` (`video/still_cache.*`) is used like the texture cache: the
page asks for its still every frame, and a job nobody asks for any more
stops. One worker thread of low priority (nice 10) looks on disk first. If
the still is not there it waits until the row has been pointed at for
0.2 s, so a ray sweeping down the list makes none, then makes it. The
answer comes back through `MainQueue`, and the page loads the JPEG through
the image loader and the texture cache like any other picture. Nothing
opens, probes or decodes a file on the render thread.

`makeStill` (`video/still_maker.*`) opens the file with libavformat,
seeks to the keyframe at or before the middle and decodes that one picture,
then libswscale brings it down to at most 640x480. In a transport stream,
which has no index, it is the first keyframe after the middle. Where the
middle gives nothing (cut short, no index, broken there, or no length) it
takes the first picture of the file.

- Software only. The headset's hardware decoder is fragile and the player
  may need it, so the decoder comes from a list that leaves out every
  hardware one, and FFmpeg gets the same list for the decoders it opens
  while looking for the streams. Two threads.
- No more than 6 s per try, 192 MB read, and pictures up to 100 million
  pixels. Cover art does not count as video. A playlist named as a video
  cannot reach the network.
- 3D and 180/360 files show the left eye at its right shape, by the same
  `resolveLayout` as the player, with the layout picked for the file there.
  Turned video and pixels that are not square come out right.
- HDR (PQ and HLG) and BT.2020 go through linear light: 203 nits is SDR
  white, a curve brings the picture's own peak down to it, then BT.709
  colors. It is close to the player's picture, not the same.

The stills are in `stills/` in the cache folder (about 40 KB each), named
by a hash of the path, size, modified time and picked layout, with the
video's length and size in a JPEG comment. Over 64 MB the oldest go.
Nothing is written beside the videos. A file that gave no still shows a
film icon and is tried again after a minute at the earliest.

No still is made while a video opens or plays: `App` ends every frame with
`endFrame`, which stops the job outside the browser. A stop takes effect at
the next read or packet; a picture being decoded is finished first. FFmpeg
cannot break off a read that hangs on a card that went away, so closing
the app waits 0.25 s for the worker and then leaves it behind.

### Playback of library items

`Repository::playable` fetches the item with its media sources and builds
a direct play URL (`/Videos/{id}/stream?static=true&mediaSourceId=...`):
the original file, no transcode. The auth header goes to mpv as
`http-header-fields` (set as a node list, since the value has commas).
External subtitle streams are added with `sub-add` once the file opens.
Network streams get a deep read-ahead (`cache=yes`, 768 MiB ahead and
96 MiB behind: about 75 s of an 80 Mbit/s file) and FFmpeg's reconnect
options (`reconnect_streamed`, `reconnect_on_network_error`, up to 8 s
between tries, `network-timeout=20`), so a short drop is covered from the
cache while the stream reconnects at the same byte. Local files keep
150 MiB.
Playback resumes from the server's resume point unless the item is nearly
done; Start over plays from 0.

`media/playback_session.*` reports start when the file opens, progress
every 10 s and on pause or seek, stop when leaving, and at the natural end
reports stop at the end and marks the item played. It also saves the
position on the device every 3 s (see Progress and sync). Reports go out
one at a time, in order, on a thread of their own: a progress report the
server took after the stop would start the session again.

The resume rule matches Jellyfin's defaults (MinResumePct 5, MaxResumePct
90; `stopResult` and `resumePoint` in `media/model.h`). A stop at 90% of
the runtime or later (the credits, Up Next, Back) counts as played: the
stop report goes out, then `setPlayed`, and the device saves position 0,
played. A stop before 5% saves position 0. Without a runtime from the item
or the player the position stays as it is. Continue Watching (online after
local progress is applied, and offline), the Resume buttons and the start
position all take 5% to 90% as a resume point, so an item stopped at 92%
does not show even before a sync.

Up Next: for episodes the next one is fetched at start. A card shows when
a chapter named like the credits starts ("Credits", "End Credits",
"Ending", "ED", "Outro", "Closing", "End titles"; only one in the last 30%
of the file and at least 5 s long), else 30 s before the end (past half
way), over the lower right of the picture, lifted
above the controls while they show. At the end it counts down 8 s and
plays the next episode; Play starts it now, the close button or Back
dismisses it.

Scrub previews: if the item has trickplay sheets,
`ScrubBar::previewProvider` returns the sheet texture and the thumbnail's
rectangle for the time under the pointer or the last stick step. Sheets
load through the texture cache like artwork. Items without trickplay show
the time bubble only.

## Downloads and the offline library

### Pieces

| File | Job |
|---|---|
| `media/library_repository.*` | the repository the UI holds: routes each call to the server or the downloads, decides online or offline, owns the queue and the local progress, runs the sync |
| `media/offline_repository.*` | the same answers as the server (home, libraries, pages, seasons, episodes, next up, search, playable) built from what is downloaded |
| `media/downloads.*` | the download queue and transfers |
| `media/offline_store.*` | typed access to the offline tables |
| `media/sync.*` | local progress (`LocalStates`) and the conflict rule (`planSync`) |
| `media/volumes.*` | internal storage and mounted cards |
| `media/background.*` | downloads after the app closes: the queue lock, the download service, its systemd unit, charger detection |
| `browse/downloads_screen.cpp` | the downloads view |

The browse screens are shared: a page does not know whether the server or
the downloads answered it. Item ids are the server's in both, so a page
stays valid when the mode changes.

### Storage

The local store (`meta.db`) is at schema version 5. Version 1 stores (the
cache) open and gain the tables below; the cache rows stay. Version 3
added `track_prefs`; version 4 added `source` and `source_url` to
`downloads` for videos by address (see youtube.md); version 5 added
`layout` to `track_prefs`.

| Table | Rows |
|---|---|
| `downloads` | one per movie or episode asked for: state, error, volume id, folder, file name, total, done and synced bytes, side file bytes, times, the item JSON, side files (subtitles, trickplay) |
| `offline_items` | show and season metadata for offline pages |
| `user_state` | position and played state saved on this device, `dirty` until the server has it |
| `track_prefs` | audio and subtitle choice per library, show or movie; 3D and 180/360 layout per file |

Media files live on the chosen volume, under `manatee/<library key>/` on
a card or `<data>/downloads/<library key>/` on internal storage
(`<data>` is `$XDG_DATA_HOME/manatee`, or `<config-dir>/data`). Each
download has its own folder (`<item id>.<n>`) with `media.<container>`,
`subs/<index>.<ext>`, `trickplay/<n>.jpg` and `item.json`, a copy of the
metadata. Artwork (posters, backdrops, logos, stills, cast photos) goes
to `<cache>/<library key>/offline-art/` on internal storage, so pages keep
their pictures while a card is out. It is shared between items and
removed when nothing refers to it.

With no session (never signed in, signed out, or the token expired) the
app opens the store named by `library.key` in the settings file, so
downloads still open and play, or a store named `local` before the first
sign-in, which then moves to the library's name (see youtube.md, Without
Jellyfin). Downloads, Files and the YouTube tab work either way. The
first page is then home with downloads, the YouTube tab if YouTube was
used, the welcome page on the very first run (`welcome.seen` unset), and
home otherwise. Signing out, or a session the server ends with nothing
downloaded, opens home with the sign-in page over it.

### Download engine

- Movie or episode: one row. Season or show: the episode list comes from
  the server (`isMissing=false`) and each episode becomes a row. Rows run
  in the order they were added, two at a time; rows that go through
  yt-dlp (YouTube) one at a time, 5 s apart. A yt-dlp row's total is the
  sum of the chosen formats' sizes, set as soon as yt-dlp has resolved,
  and its progress counts across the picture and sound files once (see
  youtube.md). The worker updates a copy of the row; the total, title and
  pictures go to the manager's copy as they arrive, since that is what
  the views read. A row whose size is unknown shows only the bytes so far
  and counts as no progress, not as done.
- Each download first fetches fresh metadata, the show and season
  metadata, artwork at the widths the pages use (posters 720 px, backdrops
  1920, logos 800, thumbs 960, cast 240), external subtitles and trickplay
  sheets, then the file itself from `/Videos/{id}/stream?static=true`: the
  original, no transcode.
- The file is written to `media.<ext>.part` and renamed when complete,
  then the folder is synced. Every 32 MB the part file is synced to disk
  (`fdatasync`) and the synced length saved. A resume asks for
  `Range: bytes=<synced>-` after cutting the part file back to that
  length, so a kill or power cut never leaves bad bytes in the middle. A
  server that ignores the range (200) restarts the file in the same
  transfer; a range answer that does not match starts over.
- A dropped connection retries: after 1 s if it moved data, otherwise
  after 5 s, doubling to 5 minutes. A stall of 30 s with no data counts as
  dropped. Nothing polls: one thread waits in `poll()` on an eventfd (new
  work), the earliest retry, and `/proc/self/mounts` (a card coming or
  going).
- Before the file starts, the volume must have room for the rest plus
  256 MB. A write that fails with no space (or a file too big) deletes the
  part file and marks the download failed with "Disk full". A FAT32 card
  refuses files over 4 GB up front.
- Pause cancels the transfer and keeps the part file. Quitting does the
  same but leaves the row queued, so it resumes on the next start, or in
  the download service (below).
  Removing a running download cancels it and deletes its folder.
- Progress reaches the UI as a version number (`downloadsVersion()`) and
  at most two main-loop wakeups a second.

### Background downloads

With the setting on (Settings, Downloads, After closing), downloads go on
after the app closes. `manatee --download-service` runs the same
`LibraryRepository` with its `DownloadManager`, yt-dlp source and progress
sync, and nothing else: no window, GPU, OpenXR or mpv. It is part of
`main.cpp`, so the headset build (no desktop front end) has it. It opens
the same settings, store and volumes as the app (`--config-dir`,
`--cache-dir` and `--dev-session` work the same), picks the store the app
would (the session's library, else `library.key`, else `local`), and signs
in with the saved session. Rules are the app's: two transfers at once,
yt-dlp one at a time, resume from the synced length, retries.

One process owns the queue. The app and the service both hold an `flock`
on `<data>/downloads.lock` while they run, and the holder writes its
process id into it. Starting, the app tries the lock; if a process whose
command line has `--download-service` holds it, the app sends it SIGTERM
and waits up to 8 s, then SIGKILL and 2 s more. The service reads the
signal through a `signalfd`, cancels its transfers (part files and the
synced length stay; yt-dlp keeps its `.part` files), releases the lock
and exits; the app then opens the queue and carries on. A handover takes
20 to 50 ms. Another app holding the lock is left alone. The kernel drops
an `flock` when its process dies, so a crash leaves no stale lock, and the
id in the file is only used while the lock is held.

When the app ends cleanly (quit, SIGTERM, SIGINT or SIGHUP, which `main`
turns into a quit) and owned the lock, `main` releases it and, unless the
run was `--offline`, looks in the store: with rows queued or downloading
and the setting on, it notes the time in `downloads.background_since` and
starts the service:

- With the default folders, through systemd: it writes
  `~/.config/systemd/user/manatee-downloads.service` (when missing or
  different; then `systemctl --user daemon-reload`) with `ExecStart`
  pointing at `manatee.sh` beside `bin/` (so `LD_LIBRARY_PATH` is right),
  else the program itself, and runs `systemctl --user start --no-block`.
  `tools/deploy-frame.sh` writes the same unit. The unit has no
  `[Install]` section: nothing starts it but the app. It runs at `Nice=10`
  with low IO priority.
- Otherwise, or when systemctl fails, as a process of its own in a new
  session (`posix_spawn` with `POSIX_SPAWN_SETSID`), with the same folder
  options.

The service waits up to 15 s for the lock (the app may still be closing)
and up to 30 s for a network route, then exits if either is missing or
nothing is queued. Running, it sleeps in `poll()` on the main queue's
eventfd and the signal fd with a 5 s timeout for its checks; it exits when
nothing is queued or downloading, when no route has existed for 60 s, or
when nothing has moved for 3 minutes (server away, retries far apart).
Before exiting after a finished queue it lets a sync pass end. It logs to
`downloads.log` next to the app's log, kept the same way.

Finish on the charger (`downloads.charger`): while the headset charges,
the service runs `systemd-inhibit --what=sleep --mode=block ... cat` with
`cat` reading a pipe the service holds, and closes the pipe to release
it: when the queue is done, when the charger goes, or when the service
dies. Charging means a `Mains`, `USB` or `Wireless` supply in
`/sys/class/power_supply` with `online` 1, or a `Battery` that is
`Charging`, `Full` or `Not charging`; supplies with `scope` `Device`
(controllers) do not count. `MANATEE_POWER_SUPPLY` points at a fake
folder for tests.

The next app run reads `downloads.background_since` and sets it to 0; the
Downloads tab counts rows completed since that time ("2 finished while
Manatee was closed") until the page closes.

Gaps: a process killed with SIGKILL (or the runtime tearing it down without
a signal) does not start the service; the queue waits for the next run. The
service does not run while the headset sleeps; downloads resume when it
wakes. There is no watchdog.

### Volumes

`VolumeList` lists internal storage first, then every mount from the mount
table under `/run/media/`, `/media/` or `/mnt/` with a disk filesystem
(vfat, exfat, ext4, btrfs, f2fs, ntfs, xfs). `/dev/mmcblk*` devices are
"microSD card", others "USB drive", with the volume label. The first
download to a card writes `manatee/.manatee-volume` with a random id;
downloads remember that id, so a card is found again if it mounts at
another path. A card that is not in the mount table is absent, even if
its old mount folder still exists (writing there would fill internal
storage). Its downloads show as unavailable (a card mark on cards and
pages, "Card not found" on the button, "Insert the card to play" on the
page) and nothing is deleted. Removing such a download only forgets it;
its files stay on the card.

A card used under the app's old name has `matinee/.matinee-volume`. The
first time the card is listed, its `matinee` folder is renamed to
`manatee` and the marker to `.manatee-volume`. If the rename fails (a
card mounted read-only, say), the old folder stays in use and the old
marker is read, so the card keeps its id and its downloads either way.

The mount table and free space come through `VolumeSource`, so tests feed
fake ones. `MANATEE_MOUNTS` (a file in mount table format) and
`MANATEE_REMOVABLE_PREFIX` do the same for whole-app runs.

### Online and offline

`LibraryRepository::start` decides the mode before the first frame:

- `--offline`: offline, and the transport refuses every request
  (`BlockedTransport`); nothing tries the network.
- No session: offline.
- No default route in `/proc/net/route` or `/proc/net/ipv6_route` (radios
  off): offline at once, no socket opened.
- Otherwise it checks the server (`GET /Users/{id}`, 2 s connect, 3 s
  total) while home shows. With downloads on the device, the first home
  answer waits up to 0.4 s for that check (with none there is nothing
  offline to open, so it does not wait). If the check fails, or has not answered in 0.4 s and
  downloads exist, home opens on the downloads. A 401 marks the session
  expired: offline with a "Sign in" tab.

While offline (not by choice) a watcher thread looks for the server every
20 s, checking for a route first, so with radios off it costs nothing.
When the server answers, the mode turns online in place: the version
number changes, the open screen fetches again from the server, answers
still in flight from the old mode are dropped, and the back stack stays.
A failed request while online with downloads present runs the check
again, which can move the app offline the same way.

The Offline tab switches to the downloads by hand. Downloads keep running
then, since the network is fine. Pressing it again goes back online.

Downloaded items play from disk in both modes. Online, the start position
comes from the server's copy unless local progress is newer.

curl looks names up on a thread; a lookup that hangs would hold up
quitting while curl waits for it. `CURLOPT_QUICK_EXIT` leaves such a
thread behind after a timeout instead.

### Progress and sync

`PlaybackSession` saves the position on the device every 3 s while it
moves, on pause, seek and stop (`Repository::savePosition`), in both
modes. Each save writes `user_state` with `synchronous=FULL`, so a kill or
power cut loses at most about 3 s. Offline pages read it at once:
Continue Watching, Next Up, progress bars, resume points.

Rows stay dirty until the server has them. A sync pass runs when the app
goes online, 3 s after a stop or watched change while online, and every
20 s while dirty rows remain. For each dirty row it reads the server's
user data (`GET /UserItems/{id}/UserData`), applies the rule below, and
sends the result (`POST /UserItems/{id}/UserData` with `Played`,
`PlaybackPositionTicks` and, when the local copy wins, `LastPlayedDate`).
A row is marked clean only if it did not change while the request ran.
The pass then fetches the downloaded items' user data (`/Items?ids=`) so
the offline pages start from the server's state next time.

Conflict rule (`planSync`):

- Played is never taken away. Played on either side stays played; an
  item marked unwatched offline stays watched if the server says so.
- For the resume position, the later time wins: the local save time
  against the server's `LastPlayedDate`.
- Except when the server counts the item as played and the device does
  not: the server's position stands. That is a stop the server counted as
  played (past its 90%) or a watched mark from elsewhere, and sending the
  local position would put a finished item back in Continue Watching. A
  rewatch keeps the item played on the device (`savePosition` keeps the
  flag of an unsent change, else the item's own), so its newer position
  still goes up; a finish sends position 0.
- Nothing is sent when both already agree (within a second).

A playback that never sent its stop (a crash, a dead battery, no network
at the end) needs more. Jellyfin keeps the session playing and moves its
position on by itself, a second each second (`StartAutomaticProgress`),
until the session has had no report for 5 minutes; its idle check (every
5 minutes) then stops the item at that position and saves it with the
stop's date. The item comes back minutes past where it was left, or past
90% and played, gone from Continue Watching, and the rule above takes the
server's copy since its date is later. So from the start report until
the server answers the stop, the playback is kept in the store
(`OpenPlaybacks`, key `playing/<user>`, written durably with each position
save). A sync pass first handles any left over from an earlier run, or
from a stop that failed (`recoverPlaybacks`): it reads the server's user
data and, unless it shows a play somewhere else since (`planRecovery`:
dated more than 11 minutes after the last save, or a position the
server's clock could not have reached), sends the missing stop with the
last position the device saw, then `POST /UserItems/{id}/UserData` with
the resume rule's result and the last save's date, which undoes a played
flag the clock set. The local row is saved to match, clean. Items playing
now, or whose stop is still on its way, are left alone.

Once per user, the pass also clears resume points that older versions
left behind: items the server lists as resumable that are played, past
90% of their runtime, and at the position of this device's own unplayed
save get `Played` with position 0. A resume point from another device
never matches that, and the server never keeps one past 90% itself.

The rule compares the device clock with the server's.

### Subtitle choice

The server check reads the user's `SubtitleLanguagePreference` and
`SubtitleMode` and keeps them in the settings file (`subs.lang`,
`subs.mode`) for offline starts. `chooseSubtitles` (model.cpp) turns them
into a choice per file: Always picks the preferred language, an embedded
track first (mpv `slang`), else an external one; OnlyForced picks a
forced track; None turns subtitles off; Default and Smart keep tracks
flagged default or forced. External tracks are added with `sub-add
select` when chosen.

### Audio and subtitle choice

Each library can have a default audio language and a subtitle setting,
set with the Audio and Subtitles pills on its grid. A track picked by hand
in the player is kept for the show (episodes) or the movie. Both live in
the local store (`track_prefs`, keyed `lib/<id>`, `show/<id>`,
`movie/<id>`), so they are per server and user and work offline.

Which choice wins, for audio and subtitles separately:

1. the pick by hand for this show or movie;
2. the library's default;
3. the server's preference and the file's flags, as before.

`chooseTracks` (`media/tracks.cpp`) makes a plan from the item's stream
list; the player resolves it against mpv's own track list in the
`on_preloaded` hook, before mpv picks tracks, so the wrong language never
plays first. A language with no matching track falls back to the next
rule, and a plan that finds nothing in mpv's list leaves mpv's choice.

Matching: codes are compared after mapping to ISO 639-2 (`ja`, `jp`,
`jpn`; `zh`, `chi`, `zho`; `en`, `eng`; region suffixes dropped). Among
audio tracks in the language: not commentary, then the default flag, then
most channels.

Subtitles: Off turns them off; a language picks a track in it. Auto keeps
the server's choice, and when the audio that will play is in another
language than the user's subtitle language (English if none is set) it
turns on subtitles in the user's language, unless the server mode is
None. Between a full track and a signs-and-songs track in the language:
full when the audio is in another language, signs when the audio is
already in that language (a pick by hand keeps its kind). A track counts
as signs by its title ("Signs", "Songs", "Forced"; "Full", "Dialogue" or
"Translation" mean full), else by its forced flag, since files often flag
them wrongly.

The pills offer the languages found in a random sample of 60 of the
library's files (`/Items?fields=MediaStreams`, stored like every answer),
most common first, named in words; codes with no known name are left out.
Without a sample (offline with nothing downloaded from it) they offer
eight common languages.

The library of an item comes from `/Items/{id}/Ancestors` (the
`CollectionFolder`), looked up once per show or movie and stored
(`libof/<id>`). Downloads keep it in their item metadata; downloads made
before that get it on the next sync pass, one lookup per show.

### Download state in the UI

| State | Card disc | Detail button |
|---|---|---|
| not downloaded | none | download arrow |
| queued | faint ring | ring, "Queued" |
| downloading | accent ring filling | ring, percent |
| paused | dim accent ring, pause mark | pause mark, "Paused" |
| downloaded | arrow over a tray | "Downloaded" (a show: "N episodes") |
| failed | warning mark | warning, the reason |
| card out | card mark | card, "Card not found" |

On a movie or episode the button starts, pauses or resumes; on a
downloaded one the first press asks "Remove?" on the same button and the
second removes. On a show it opens a list: the selected season, the whole
show, the focused episode, and Manage downloads. Remove buttons in the
downloads view work the same way; the question lapses after 4 s or when
focus leaves.

## Videos by address and YouTube

Paste media URL on the Downloads tab plays or downloads a video by its
address: a media file directly, a page (YouTube and the other sites
yt-dlp reads) through yt-dlp, which the app runs as a subprocess and keeps
up to date on its own, with Deno for YouTube's player challenges. Such
videos get ids of their own (`yt:`, `web:`), never reach Jellyfin, and
download into the same store and volumes as library items.

The YouTube tab browses YouTube through its own JSON API (InnerTube,
`media/innertube.*`) with the web client and no account: search, video
pages with related videos and comments, channel pages with their sorts.
`YoutubeRepository` (`media/youtube_repository.*`), owned by the library
repository and reached through `Repository::youtube()`, answers the pages
from the local store first and then InnerTube, or from the downloads
alone when YouTube is out of reach; it needs no Jellyfin session. Videos
play and download through yt-dlp as above, with a size choice for
downloads (`Repository::videoQualities`, `downloadVideo`). Progress stays
on the device. A stream whose addresses are about to expire is resolved
again and reopened at the same position (`App::refreshWebStream`). A
finished YouTube download keeps the first page of its comments in its
folder: `DownloadManager::setWebExtras` runs `YoutubeRepository::saveComments`
on the download thread after the files and pictures, and
`DownloadManager::folderOf` finds that folder again offline.

Signing in to YouTube uses the TV app's code flow
(`media/youtube_auth.*`): the app shows a code, the user approves it on a
phone, and the refresh token goes to `<config>/youtube.json` (mode 0600).
The app owns the `YoutubeAuth`, so the account survives Jellyfin sign-ins
and store changes; `LibraryRepository::Options::youtubeAuth` hands it to
the YouTube repository. Signed in, the tab adds the account's feeds from
InnerTube's TV client with the token; everything else stays anonymous,
and yt-dlp never gets the account. A Settings switch lets yt-dlp try a
video that needs an account once more with Firefox's cookies
(`MediaTools::setCookiesFallback`).

The app is also a cast target for the phone's YouTube app ("Link with TV
code", YouTube's Lounge protocol). `media/lounge.*` holds two parts:
`lounge::Cast`, a state machine with no network that turns the phone's
messages into player actions (`Load`, `Play`, `Pause`, `Seek`, `Volume`,
`Stop`) and the player's state into the messages the phone expects, and
`Lounge`, which owns the pairing (`<config>/lounge.json`, mode 0600), a
thread for the long poll of the bind channel, a thread that sends in
order, and a timer for the hidden app. The app owns both (not the
library store, and not the download service). Messages reach the main
thread through the main queue; `App::castMessages` runs them through the
state machine and acts on the player (`App::castOpen` plays `yt:<id>`
through the usual `play` path from whatever page is open), and
`App::castTick` reports the player each frame while a phone is
connected. The session runs while casting is allowed and a phone has
linked, or while the Link with TV code page is open; `App::setLifecycle`
tells the `Lounge` when the app is hidden, and it closes the session
after five minutes of that. The design, comments, sign-in and the cast
target are in [youtube.md](youtube.md).

All of this sits behind the CMake option `MANATEE_YOUTUBE` (on by
default; the Steam build turns it off). Off, CMake leaves out
`media/innertube`, `youtube_repository`, `youtube_auth`, `lounge`,
`ytdlp`, `media_tools` and every `browse/youtube_*` file, and
`#if MANATEE_YOUTUBE` blocks drop the code that uses them (the app's
comments panel and cast target, the tab and Settings rows, the script
commands, the tests). Paste media URL then plays and downloads media
files and HLS or DASH playlists only; `LibraryRepository::lookupUrl`
refuses a page address with a plain reason.

## Casting from the Jellyfin apps

The app shows up in the "Play on" list of the Jellyfin phone apps and of
jellyfin-web's cast menu, and does what that remote sends. Two things put
a session in the list: its capabilities and an open websocket. The server
lists a session as remote-controllable (`SupportsRemoteControl`) only
while both hold.

`media/jellyfin_remote.*` has two parts, as the Lounge does:

- `jfremote`: no network. `parseMessage` reads the socket's JSON
  (`{"MessageType", "Data"}`); `capabilitiesBody` is the body of
  `POST /Sessions/Capabilities/Full` (`PlayableMediaTypes` Video and
  Audio, `SupportsMediaControl`, the commands in `supportedCommands`);
  `socketUrl` turns the address in use into
  `ws(s)://.../socket?api_key=&deviceId=`; `Queue` is the list the phone
  sent, with a playlist item id per entry; `playerTrack` and
  `jellyfinStream` turn Jellyfin stream indexes into mpv track ids and
  back. Jellyfin numbers a file's streams in container order with
  external subtitles after them; mpv numbers each kind from 1, the file's
  own tracks first, then the ones it was handed. So the n-th embedded
  stream of a kind is the n-th embedded track, and the same for external
  ones.
- `JellyfinRemote`: one thread. While wanted, it posts the capabilities,
  then opens the socket with the same `Authorization` header as every
  other request (so the server ties it to the same session), sends
  `KeepAlive` every half of the server's `ForceKeepAlive` period (60 s on
  the server, so every 30 s), and hands every other message to the app.
  It drops the socket and connects again when the address in use moves
  (`ServerBase::version`, shared with the repository through
  `LibraryRepository::jellyfinBase`), when the session changes, when the
  server says nothing for three keep-alive intervals, and after a close
  or a failed send. Failed tries wait 2, 4, 8 ... up to 60 s; being shown
  again or a settings change tries at once.

`net/websocket.*` is a small text-only websocket client over libcurl
(`CURLOPT_CONNECT_ONLY` 2, `curl_ws_recv`, `curl_ws_send`, a `poll` on the
socket). curl answers pings itself. Debian 13 ships libcurl 8.14 with
websockets on, as does the desktop.

The app owns the remote, not the library store: `App::openRepository`
hands it the session and addresses, and `App::castTick` sets it wanted
each frame while casting is allowed (Settings, Server, Casting, saved as
`jellyfin.cast`, on by default), the repository is signed in and online.
`--offline` never makes one. `App::setLifecycle` tells it when the app is
hidden; after five minutes hidden the socket closes, and it opens again
when the app is shown, as the YouTube cast session does.

Messages reach the main thread through the main queue
(`App::jellyfinMessage`):

- `Play` builds the queue: `PlayNow` replaces it and plays the entry at
  `StartIndex` from `StartPositionTicks` (from the start when not given);
  `PlayNext` adds after the entry playing, `PlayLast` at the end, both
  start playing when nothing does. Something started in the headset
  joins the queue first, so it stays the entry playing. The server
  already expands shows and seasons into episodes, makes instant mixes
  and shuffles before it sends. The item opens from any page through the
  usual `play` path (`App::jellyfinOpen`), so a download plays from disk.
  `MediaSourceId` picks that source (`Item::playSourceId`), and the audio
  and subtitle streams are set once the file is open, after the player's
  own choice. Hidden, the item opens paused. The end of an entry opens
  the next one instead of the Up Next card.
- `Playstate`: Stop (also empties the queue), Pause, Unpause (not while
  hidden), PlayPause, Seek, Rewind (10 s), FastForward (30 s), NextTrack
  (the queue's next entry, else the next episode), PreviousTrack (the
  entry before within the first 5 s, else back to the start).
- `GeneralCommand`: SetVolume, VolumeUp and VolumeDown (5 at a time),
  Mute, Unmute, ToggleMute, SetAudioStreamIndex and SetSubtitleStreamIndex
  (kept for the show or movie, as a pick in the player is),
  DisplayMessage (the notice over the screen, for its `TimeoutMs` up to
  15 s), GoHome (stops playback, opens home), Back, Select and MoveUp,
  MoveDown, MoveLeft, MoveRight (the stick's steps; not while hidden).

The phone reads what plays from the playback reports, so they carry more
while this exists: `LibraryRepository::playerReport` (the app's
`App::jellyfinReport`) adds `VolumeLevel`, `IsMuted`, `AudioStreamIndex`,
`SubtitleStreamIndex`, `NowPlayingQueue` and `PlaylistItemId`
(`jf::addPlayerReport`). Something started in the headset reports a
queue of one. A command that changes what the phone shows asks
`PlaybackSession::reportSoon`, a progress report half a second later,
once mpv has applied it; one also follows each start, when the tracks are
known. The volume is the player's own (shared with the YouTube cast).

Each connect, disconnect and command is a `jellyfin cast:` log line;
tokens never are, and neither is the text of a message.

Songs: the capabilities name Audio, so the phone offers the app for
music too. Jellyfin's `Audio` items count as videos and play with a dark
screen; no music library shows in the browser.

## AirPlay

An iPhone or iPad mirrors its screen to Manatee (Control Center, Screen
Mirroring, "Manatee"). The AirPlay side is UxPlay
(https://github.com/FDH2/UxPlay, 1.73.7). It is GPL-3 and Manatee is MIT,
so UxPlay runs as a separate program that the app starts and stops; none of
its code is in manatee. The headset build carries it in `libexec/uxplay`
(see steam-frame-deploy.md). On a desktop the app looks for `uxplay` beside
the program, then on `PATH`; `MANATEE_UXPLAY` names one.

```
iPhone ──AirPlay──▶ UxPlay ──RTP H.264 (-vrtp)──▶ relay ──▶ mpv (airplay.sdp)
                      │    ──RTP L16   (-artp)──▶   │
                      └── its output on a pty ──▶ AirplayReceiver ──▶ App
```

`media/airplay.*` has the parts:

- `airplay::uxplayArgs`: `-n Manatee -nh -nohold -fps 60`, and the two
  forwarding options. `-vrtp` makes UxPlay skip its own decoder and window
  and send the decrypted H.264 as RTP to a port; `-artp` sends the sound,
  which UxPlay decodes (AAC-ELD while mirroring), as 16-bit stereo at
  44.1 kHz. Both go to 127.0.0.1 only. `-nohold` lets a second phone take
  over from the first.
- `airplay::parseLine`: UxPlay's own log lines read as events: ready, a
  device asking to connect (its name and model), mirroring started, the
  first picture, mirroring stopped, the device lost, a failure. These are
  UxPlay's log texts, so a new UxPlay release needs them checked; the app
  warns when the version is not the one it was built for.
- `airplay::Session`: no network, no threads. It opens the player when
  mirroring starts and closes it when it ends. With `-nohold` a new phone's
  start can come before the old one's end, so it counts starts and stops.
- `AirplayRelay`: one thread between UxPlay and mpv (below).
- `AirplayReceiver`: one thread. It runs UxPlay while AirPlay is on
  (Settings, AirPlay, saved as `airplay.on`, off by default). UxPlay runs
  on a pseudo-terminal, so its output comes line by line (to a pipe it
  would sit in a buffer), in a process group of its own, with SIGTERM set
  to reach it when the thread that started it ends, so it never outlives
  the app, even one killed with SIGKILL. The receiver restarts UxPlay when
  it dies, after 1, 2, 4 ... up to 60 s (a run that lasted a minute starts
  the count again), stops it when AirPlay is turned off, when the app has
  been hidden for five minutes (as the cast sessions do;
  `MANATEE_CAST_HIDDEN_S` changes it) and with the app, and starts it
  again when shown. Every line goes to `airplay.log` (see Logs).
  `--offline` never makes one, and the background download service has no
  app, so it never runs UxPlay.

### Announcing

A phone finds receivers by multicast DNS (Bonjour). UxPlay registers two
services through Apple's dns_sd API: `_raop._tcp` ("<MAC>@Manatee") and
`_airplay._tcp` ("Manatee"). Avahi's `libdns_sd` needs an avahi-daemon
that publishes, and SteamOS turns publishing off in
`/etc/avahi/avahi-daemon.conf` (`disable-publishing=yes`,
`disable-user-service-publishing=yes`, `publish-addresses=no`), which an
app from Steam cannot change; UxPlay then logs `No DNS-SD Server found`.
So the headset build carries its own:

- `media/dnssd_shim.c`, built as `libdns_sd.so.1`, goes in the bundle's
  `lib/` in place of Avahi's. It has the seven calls UxPlay 1.73.7 uses
  (DNSServiceRegister, DNSServiceRefDeallocate and TXTRecordCreate,
  SetValue, GetLength, GetBytesPtr and Deallocate; checked against
  UxPlay's `lib/dnssd.c` and the binary's imports). DNSServiceRegister
  connects to a unix socket in the abstract namespace named by
  `MANATEE_DNSSD_SOCKET`, sends the name, type, port and TXT record
  (`media/dnssd_shim.h` has the format) and returns success once the app
  answers. Closing the connection withdraws the service, so
  DNSServiceRefDeallocate does that, and so does UxPlay exiting or
  crashing. With no app to talk to it returns kDNSServiceErr_Unknown, as
  Avahi's does with no daemon.
- `MdnsAnnouncer` (`media/mdns.*`) listens on that socket. It takes
  connections from programs of the same user only (`SO_PEERCRED`), at
  most eight, and closes one that has not registered within 5 s. The receiver
  starts it before the first UxPlay, gives UxPlay the variable, and
  withdraws everything when UxPlay ends. While a service is registered it
  holds UDP 224.0.0.251:5353 with `SO_REUSEADDR`, beside avahi-daemon
  (each socket gets a copy of every multicast packet), and joins the group
  on each interface that is up and multicast-capable (`wlan0`, `wlanap`
  for the headset's hotspot, `usb0`; not the loopback or container
  bridges), looking again every 5 s.
- `mdns::Responder` is the protocol (RFC 6762 and 6763), with no sockets,
  clock or threads, so the tests drive it on a made-up clock. It has a
  host name, `manatee-XXXX.local` (four hex digits from
  `/etc/machine-id`). A new service is probed for three times 250 ms
  apart (without the QU bit: a unicast answer to port 5353 could reach
  avahi-daemon's socket instead), once there is an interface to probe on,
  then announced twice a second apart: the PTR for the type and
  for `_services._dns-sd._udp`, the SRV and TXT, and an A record for the
  interface it goes out on, with an NSEC that says there is no IPv6
  address. It answers questions for those names on the interface they
  came in on: after 20 to 120 ms for shared records, at once for unique
  ones, by unicast when the question asks for that, and with the asker's
  ID and a TTL of 10 for a plain DNS query from another port. It leaves
  out answers the asker already holds and sends a record to the group at
  most once a second. A probe for a name it holds gets an answer at once.
  When another device answers with other data for one of its names, it
  renames ("Manatee (2)" for a service, `manatee-XXXX-2` for the host)
  and probes again; when two devices probe for one name at once, the
  lower records wait a second. Withdrawn services get goodbyes (TTL 0),
  sent twice 250 ms apart since Wi-Fi drops a multicast packet now and
  then; the host's address goes with the last service. A new host name
  after a conflict withdraws the SRV records naming the old one, and the
  services answer again once the new name is probed. Packets from outside
  an interface's subnet are dropped (RFC 6762, 11), and our own probes and
  answers coming back, on any of our interfaces, are no conflict;
  questions from this host (`avahi-browse` on the headset) get answers.
  A renamed service is cut on a character boundary to fit the 63-byte
  label. IPv4 only.

On a desktop, UxPlay comes from the system and uses its Avahi, which
publishes as usual. The variable is set but nothing connects, so the
announcer never opens a socket on the network.

### The relay

mpv opens `<cache>/airplay.sdp` (H.264 and L16 on two local ports) with
lavf's RTP demuxer and plays it like any other file, but decoded in
software. On the Frame the V4L2 decoder failed at the start of a real
iPhone's stream, mpv went on in software from the middle of it, and with
the reference pictures gone the screen showed green blocks until the
phone's next key picture, which comes only when the picture changes size.
A phone's H.264 decodes at about three times real time on one core of the
Frame (a 1080p 8 Mbit/s clip: 179 pictures a second, one thread,
`low_delay`). A live stream also never counts for or against the hardware
in the decode policy. Two things about UxPlay's stream need the relay in
between:

- Every picture carries the same RTP timestamp: UxPlay pushes the pictures
  into its pipeline without times. mpv then makes up times of its own,
  reports an A/V desync, and in tests the picture fell seconds behind. The
  relay stamps each picture (all packets up to the marker bit) with its
  arrival time at 90 kHz, and numbers the packets itself, so a new UxPlay
  pipeline (after a size change) does not look like lost packets. Over
  Wi-Fi pictures often arrive in bursts, several in one tick, and mpv
  drops a picture whose time is not after the last one ("Invalid video
  timestamp"), so each picture is stamped at least 1 ms after the one
  before.
- The phone sends a key picture only when mirroring starts or the picture
  changes size. A player that starts listening after the first picture
  would wait until the phone turned. So from the picture that carries a
  sequence parameter set on, the relay keeps every packet (up to 32 MB)
  until mpv has the file open (`MPV_EVENT_FILE_LOADED`; the sockets are
  bound by then), hands them over in 96 KB steps, and sends the rest as it
  comes.

The sound passes through, renumbered onto a clock of the relay's own.
mpv's clock follows the sound, so a phone that sends no sound would stop
the picture: after 100 ms without sound the relay sends silence in 10 ms
packets until sound comes again.

### Playing it

`App::airplayOpen` opens the player from any page, as a cast does: it
stops what plays, loads the SDP with `LoadOptions::live` and shows the
notice "<phone name> connected". A live load passes these mpv options for
that file only (with `loadfile`, so they end with it):

- no cache and no probing: `cache=no`, `demuxer-lavf-probe-info=nostreams`,
  `fflags=+nobuffer`, `reorder_queue_size=0`, and the protocol whitelist
  lavf needs for RTP over UDP;
- the decoder's `low_delay` flag: a mirror stream has no reordered
  pictures, and without it the decoder held about 40 ms;
- `untimed` and `video-sync=desync`: each picture shows when it is
  decoded; `framedrop=no`;
- `audio-buffer` of 30 ms (`LoadOptions::liveAudioBuffer`): the picture
  ends up waiting for the sound clock, so this is most of what is left.

With display timing in XR, the backend does not hold live pictures back
for their display frame.

The controls show the phone's name where the time goes and a Close button
in the middle; there is no scrub bar, skip, pause or track choice. Back or
Close stops watching, and the receiver restarts UxPlay, which drops the
phone. When the phone stops mirroring the player closes and the page
before comes back. Placement, curve, environments, Pinned and brightness
work as for any video. Going hidden while mirroring also stops
watching and drops the phone: a live picture cannot wait.

Measured on the development PC (headless, 60 Hz pacing,
`tools/fake_airplay.py` sending 1080p60 H.264 the way UxPlay does), from a
picture leaving UxPlay's pipeline to the app drawing it into the screen
surface: about 40 ms with no sound track and 60 ms with sound once
settled, with no A/V warnings (testing.md, AirPlay runs). At the start the
decoder's set-up (about 150 ms) leaves a few pictures queued. A 60 Hz
display draws them one per frame while the phone sends 60, so they drain
only when the phone sends fewer (a still screen) or the display is faster
(the Frame runs at 90 Hz). Before the relay restamped the pictures, the
delay grew to 4.5 s. The phone's encoder, the network, UxPlay's decryption
and the headset's own decoder come on top.

### Not handled

- AirPlay video from apps (a URL handed over, as Infuse or Photos do):
  UxPlay supports it only for the YouTube app (`-hls`), plays it in its
  own GStreamer player and does not pass the address on. YouTube already
  casts with Link with TV code, so `-hls` stays off.
- Sound only (Manatee as a speaker): the sound reaches the relay, but
  nothing opens a player for it.
- H.265 (`-h265`, up to 4K) and a PIN or password for new phones.
- DRM: apps such as Netflix or Apple TV show black when mirrored.

## Media buttons

Headphone buttons and media keys reach the app over D-Bus.
`media/mpris.*` shows it as a media player (MPRIS 2.2) at
`/org/mpris/MediaPlayer2`, in two places:

- the session bus, as `org.mpris.MediaPlayer2.manatee` (with
  `.instance<pid>` added when another copy has the name), for media keys,
  `playerctl` and desktop widgets;
- BlueZ, on the system bus: `org.bluez.Media1.RegisterPlayer` on every
  adapter. BlueZ then calls Play, Pause, Next, Previous or Stop for a
  button, and tells the headphones the status, from which they choose
  between Play and Pause.

The BlueZ part has run only against the stand-in in the tests, not yet on
the headset with real headphones.

`Mpris` has one thread for both connections. It drives libdbus through its
watches and never waits for an answer, so a stuck bus holds up neither
the app nor quitting. A bus that is missing or goes away is tried again
after 5, 10, 20 ... up to 60 s, with one log line per reason. Adapters come
from `GetManagedObjects` and `InterfacesAdded`; `NameOwnerChanged` tells
when bluetoothd starts again, and the player registers anew. Asking never
starts bluetoothd.

Each frame `App::pushMediaState` hands over a `State`, and only a change
wakes the thread: `PropertiesChanged` carries what differs from what was
last sent. The position is not in it, as the spec asks. A position more
than a second away from where a listener would put it (a seek, a stall, a
video resumed midway) sends `Seeked`. BlueZ counts the time itself and
starts at 0 with new metadata, so it needs those. The metadata is the
title, the show or channel, the length and a track number; never an
address, an item id or artwork, as a Jellyfin picture's address can hold
the token.

Buttons go through the main queue to `App::mediaCommand`. Play, Pause,
Next, Previous and seeking are the `App::remote*` functions, shared with
the Jellyfin remote. Next takes the phone's queue (Jellyfin or YouTube)
first, then the next episode. Previous goes back to the start, or to the
entry before within the first 5 s. Rules of their own:

- Stop pauses. Some headphones send it when taken off or switched off,
  and closing the video there would lose more than a pause does.
- With nothing loaded the status is Stopped, every `Can...` is false and
  buttons do nothing. BlueZ then passes Play, Pause, Next and Previous on
  as ordinary key presses.
- Hidden (asleep or minimised), the video shows as Paused and only Pause
  and Stop are taken, so a button in a pocket does not start it.
- A mirrored phone (AirPlay) shows as Playing, and buttons do nothing.

BlueZ sends buttons to one player, as a rule the first one registered, so
another program that registered before the app gets them.

`--headless` runs leave all this off, so a script does not take the
buttons from a player in use; `MANATEE_MEDIA_KEYS=1` turns it on and
`MANATEE_MEDIA_KEYS=0` turns it off anywhere.

## Seerr

### Pieces

| File | Job |
|---|---|
| `media/seerr_api.*` | Seerr JSON to model mapping, request states, the merged search, request answers; pure functions with unit tests |
| `media/seerr.*` | the session file, the link steps, `SeerrRepository` (HTTP, store-then-server answers, quiet relink) |
| `media/library_repository.*` | holds the `SeerrRepository`, routes `tmdb:` ids to it, merges search, decides `canRequest()` |
| `browse/requests_screen.cpp`, `browse/seerr_link_screen.cpp` | the requests view and the link step |
| `tools/fake_seerr.py` | a Seerr 3.5 stand-in for tests |

Response shapes come from Seerr 3.5.1 (`seerr-api.yml`, `server/models`,
`server/entity`, `server/routes`).

### Linking

Seerr here signs in with Jellyfin accounts only. Seerr 3.4.0 added Jellyfin
Quick Connect: `POST /api/v1/auth/jellyfin/quickconnect/initiate` returns
`{code, secret}` (Seerr asks Jellyfin for the code), `GET
.../quickconnect/check?secret=` returns `{authenticated}`, and `POST
.../quickconnect/authenticate` with `{secret}` signs in, creates the Seerr
user on first use (when the server allows new users) and sets the session
cookie `connect.sid` (express-session, 30 days).

After the Jellyfin sign-in the browser pushes the Link Seerr step once. Its
address field holds the best guess: the development file's `seerr_url`, a
saved address, then names next to the Jellyfin address (`jellyfin.x` gives
`seerr.x`, `requests.x`, `jellyseerr.x`, `overseerr.x`; a bare host or port
8096 gives port 5055). The guesses are tried in the background with
`/api/v1/status`, and the first that answers fills the field unless the
user typed. Link then:

1. checks `/api/v1/status` and `/api/v1/settings/public` (Jellyfin server,
   version 3.4 or later, partial requests, image cache);
2. asks Seerr for a code and approves it with this app's own Jellyfin
   session (`POST /QuickConnect/Authorize?code=`), so nobody approves
   anything by hand;
3. checks the code and signs in to Seerr.

If Jellyfin refuses the approval, the step shows the code for approving by
hand from a signed-in Jellyfin app and polls every 3 s. "Use API key" takes
a key typed on a keyboard with a shift key; the key acts as the owner, so
the link finds the Seerr user with the same Jellyfin user id and sends
`X-API-User`. Skip leaves Seerr unlinked; the Requests tab opens the step
later. Approving a code gives whoever asked for it a Jellyfin session as
this user, so the app only approves codes from the address the user linked.

The session is saved to `<config>/seerr.json` (mode 0600) with the Seerr
user id and the Jellyfin user it belongs to; a saved session for another
Jellyfin user is ignored, and signing out of Jellyfin removes it. The
development file can carry `seerr_cookie` or `seerr_api_key` with
`seerr_url`; such a session is used and never written.

### Expiry

Seerr answers 403 for a missing session and also for "not allowed" and
"over quota". On a 401 or 403 the repository asks `/auth/me`; only if that
fails too is the session gone. It then links again in the background as
above (Seerr code, approved with the Jellyfin session), saves the new
cookie and repeats the request once. Parallel requests that find the
session gone wait for one relink. If relinking fails (or the session is an
API key) Seerr counts as unlinked: its parts leave the screens and the
Requests tab offers the link step.

### Requests and state

| Seerr | State | Card badge (top right) | Detail page |
|---|---|---|---|
| nothing asked | none | none | Request |
| request pending, media pending | Pending | clock, dim | Requested |
| approved, nothing downloading | Approved | clock, accent | Approved |
| processing with `downloadStatus` | Downloading | ring filling, arrow | ring, percent |
| partly available | Partial | half ring, play mark | Play or Watch, Request for the rest |
| available | Available | play mark, accent | Play (movie) or Watch (show page) |
| request declined, or blocklisted | Declined | cross | Declined, Request again |
| request failed | Failed | warning | Failed |

Progress is bytes done over bytes in total across the Radarr or Sonarr
queue entries Seerr reports. Lists (search, discovery) carry media status
without requests, so a failed request looks Approved there. A card that
shows Approved asks once for the title itself (`Repository::item`, stored
like every answer), which has the requests, and switches its badge to
Failed when that is the real state. Only cards that are built (on screen
or next to it) ask.

The state button opens the requests view. Request on a movie asks at once;
on a show with more than one season to ask for it opens a picker (a check
per season, All seasons, Request N seasons). With partial requests off on
the server, shows are asked for whole. The answer shows on the page at
once (the page fetches the title again for its seasons). 403 with a quota
message disables the button as "Quota reached" with the limit beside it;
403 for permission hides it and says so; 409 reloads the state ("Already
requested"); 202 says nothing is left to ask for. Quota left shows beside
the button ("2 of 5 left").

Pages of titles that are waiting or downloading fetch again every 10 s
while open. Home looks again at discovery rows when it comes back after
10 s or more, and every screen refreshes after a request (it bumps
`userDataVersion()`).

When Seerr says a title is in the library (`jellyfinMediaId`), cards in
search, discovery and the requests view open the library page, and its own
page offers Play (a movie plays the library item; a show opens the
library show).

Library shows with a TMDB id ask Seerr for the same show (`requestView`);
seasons Seerr knows that the library lacks get a Request button there too.

### Search, discovery and artwork

Search runs the library search and Seerr's `/search` in parallel. Library
answers show as soon as they arrive; Seerr's join them. Library results
come first; a Seerr result is left out when a library movie or show of the
same kind has its TMDB id or TVDB id (Jellyfin items carry `ProviderIds`),
or when Seerr links it to a library item that is already listed. People and
collections are left out.

Discovery rows come from `/discover/trending`, `/discover/movies`,
`/discover/tv` and `/discover/movies/upcoming`, fetched in parallel, 20
items each, and stored like every other answer. Home asks for them only
after its library rows are on screen, so they never delay the first paint.

Detail pages ask Seerr for `/movie/{id}/ratingscombined` (Rotten
Tomatoes and IMDb) or `/tv/{id}/ratings` (Rotten Tomatoes; a 404 means
none), `/{movie,tv}/{id}/recommendations`, and for people `/person/{id}`
and `/person/{id}/combined_credits`. Movie and show details also give
budget, revenue, release dates by kind (the US ones, else the earliest),
production companies or networks, the next episode, creators, and the
director, writers and producers from the credits. All of it is stored
like the rest.

Artwork refs for Seerr titles use the item id `tmdb` and the TMDB path as
the tag; `image()` turns them into URLs at TMDB sizes a little above the
drawn size (posters w92 to w780, backdrops w300, w780, w1280 or original,
profiles and stills w185 or w300). With Seerr's image cache on, they go
through `<seerr>/imageproxy/tmdb/t/p/...` (no session needed); otherwise
straight to `image.tmdb.org`. The image loader and disk cache treat them
like library artwork.

### Offline and stale state

Seerr parts need `canRequest()`: linked, signed in to Jellyfin, network
allowed and not offline. Offline (for any reason) and with `--offline`
there are no discovery rows, no Seerr results in search and no Requests
tab, and nothing tries the network. When Seerr does not answer but has
answered before, stored discovery rows, pages and requests come back
marked stale and their badges and state buttons fade; nothing says so in
words.

## Plane mode and tracking

### The stabiliser

`scene/tracking.*` sits between the runtime's head pose and everything
that uses it. Each frame `HeadStabilizer` gets the pose with its four
location flags and gives back a head pose that never jumps and an offset:
the difference between the app's world and the runtime's. The app places
the screen, panels, room and cursors in its own world; `buildScene` adds the
offset before they go out, and pointer rays subtract it on the way in.

| Runtime says | Head | Offset |
|---|---|---|
| position valid and tracked, moving less than 3 m/s | follows | eases toward zero at 0.12 m/s at most, if under 0.3 m; larger offsets stay |
| position valid but only inferred (drifting) | holds | follows the runtime, so the screen keeps its place in view |
| position moved faster than a head can (a jump) | holds | absorbs the jump |
| position invalid, NaN or absurd | holds | unchanged |
| orientation invalid or NaN | keeps the last orientation | |
| orientation turned faster than 1500 degrees/s | holds up to 0.2 s, then eases to it | |

A large offset that stays means the runtime moved its origin (a
relocalisation): sliding the screen back by half a metre would be worse
than leaving it where the user sees it. Recenter starts afresh.

Orientation-only placement (plane mode, or position bad for 3 s outside
it) pins the head to one point: the offset follows whatever position the
runtime reports, so the screen stays at the same distance and height from
the eyes while the head turns freely. Position good again for 5 s ends the
fallback quietly. While the fallback is on, a plane badge (84 px, larger
than the other round buttons) shows under the lower right corner of the
screen; selecting it turns plane mode on.
There is no message and no error wall.

The compositor draws world-locked layers from its own latest head pose.
When the runtime's position is invalid we cannot know which pose it uses;
the stabiliser assumes the last valid one. This is the part to check first
on the headset.

### Follow, lock and pinned

`ScreenAnchor` (`scene/anchor.*`) holds the anchor the screen is placed
from, in one of three modes:

| Mode | The screen | Plane mode needed |
|---|---|---|
| Follow | world-placed; comes back in front after the vehicle turns (below) | yes; without it Follow acts as Lock |
| Lock | world-placed until Recenter | no |
| Pinned | keeps its place in your view, following where you look and go, smoothly | no |

Follow and Lock are remembered as `plane.follow`, Pinned apart from them
as `screen.pinned`, so leaving Pinned returns to whichever of Follow and
Lock was chosen before. The quick bar has one tile for all three that
steps Follow, Lock, Pinned (Lock and Pinned outside plane mode); Settings
shows them side by side, with Follow greyed out while plane mode is off.

#### Pinned

Place the screen, pick Pinned, and from then on it keeps its place in
your view: look left, up or down, turn in the seat, walk across the
room, and it comes along, like the Steam Frame's own system windows. It
moves smoothly rather than being stuck to the head, so small head
motion does not shake it. No controller needed. `PinFollow`
(`scene/anchor.*`) is pure, with no clock, so the tests drive it with
fixed steps.

- It moves only the anchor. While pinned the anchor may have pitch, and
  roll when it sat off to one side; `ScreenGeometry` keeps the screen
  itself level whichever way you look. Leaving Pinned makes the anchor
  level again, and the app puts the placement in the level anchor so the
  screen does not move.
- The view is the head without its roll: position, yaw and pitch. The yaw
  is the line of sight's own until close to straight up or down (74
  degrees), where the crown's direction takes over bit by bit, so a tilted
  head makes no step.
- Home is the anchor's whole pose as seen from the view when it was pinned
  or a grab let go. Wherever the anchor and the screen sat then, the
  screen keeps its direction and distance in view. Adding the yaw and
  pitch apart does not do this: the screen would turn about the anchor's
  sideways axis rather than the head's, and drift as you look up or down.
- A follower trails the view, and the anchor is home as seen from the
  follower. It is on a critically damped spring, stepped with its exact
  solution, so it never overshoots or backs up and a long frame changes
  nothing. A step is 98% done in under 0.6 s; a 40 degree turn of the
  head in 0.45 s leaves the screen at home well within a second of the
  head stopping.
- A soft dead zone filters jitter and breathing. At rest the anchor does
  not move until the view is 1.5 degrees or 2 cm away. The spring pulls only
  on the part of the error past the zone, so the pull grows from nothing
  at its edge and the start shows no snap. Once moving, the zone shrinks
  away (0.1 s), so the screen ends at home rather than at the zone's
  edge. Once the error is under a tenth of the zone the zone grows back
  (0.25 s) and the spring's damping brings the screen to rest; it then
  stays put until the view leaves the zone again.
- The lag is capped. Up to 8 degrees of trailing is the spring's own;
  past that it is squeezed smoothly toward 15 degrees (0.15 m toward
  0.3 m for position), so on a fast turn the screen keeps up with the
  head rather than leaving the view.
- It uses the stabilised head, so it needs no position: with position
  lost or in plane mode the stabiliser holds the head's position and
  turning alone brings the screen round, at the same distance.
- Grabbing, resizing and turning hold it still. On release the spot
  where the screen was left becomes home.
- Recenter (a held stick click, R) keeps Pinned: home eases to straight
  ahead and the screen goes there, even from inside the zone. When the
  runtime moves its origin, a pinned screen stays where it is in view;
  only the room comes round.
- The environment stays world-placed (`room()`). Turning Pinned off
  leaves the screen world-placed where it is, which is in view.
- The panels hang on the screen's geometry, so they tilt with it; the
  side panel and the corner panels work in the screen's own frame.

| Constant (`PinFollow`) | Value | What it does |
|---|---|---|
| `kZone` | 1.5 degrees | home this far off before a screen at rest moves |
| `kPosZone` | 0.02 m | the same for position (leaning, walking, sitting up) |
| `kZoneCollapse` | 0.1 s | the zone shrinks away once moving |
| `kRegrowShare`, `kZoneRegrow` | 0.1, 0.25 s | caught up: the zone grows back |
| `kOmega` | 10 rad/s | the spring; higher is quicker |
| `kSoftLag`, `kMaxLag` | 8, 15 degrees | trailing past the first is squeezed toward the second |
| `kSoftLagPos`, `kMaxLagPos` | 0.15, 0.3 m | the same for position |
| `kMaxPitch` | 89 degrees | the highest the anchor looks up or down |
| `kSettleTurn`, `kSettleSpeed` | 0.2 degrees/s, 2 mm/s | slower than this, with the zone back, it is at rest |

#### Follow

In a vehicle the headset's yaw drifts whenever the vehicle turns, since the
cabin turns with the user. `YawFollow` watches the head's yaw against the
anchor (the direction faced at the last recenter):

- The screen may sit up to 22 degrees off to the side.
- Past that, once the head has been steady (under 12 degrees/s) for 2.5 s,
  the screen glides back in front over 2.2 s with a smoothstep curve
  (about 20 degrees/s at its fastest for a 29 degree return).
- A turn faster than 35 degrees/s counts as looking around on purpose. The
  screen then waits 8 s of stillness instead of 2.5, and coming back
  within 22 degrees cancels it. Looking at a neighbour for a few seconds
  does not drag the screen along.

Lock turns follow off: the screen stays world-locked until Recenter.

Defaults: plane mode is off; when it is turned on, follow is on. Most
moving vehicles turn (aircraft bank in holding patterns, trains curve,
cars always), and without follow every turn ends with the screen off to
one side and a Recenter press. The dwell and the wide zone keep the motion
rare and slow, and it never happens during deliberate head movement. Lock
is for straight runs or for people who prefer no automatic motion at all.
Plane mode, follow and pinned are remembered (`plane.on`,
`plane.follow`, `screen.pinned`).

Plane mode does not touch the network. Offline handling stays as phase 3
built it: no route, `--offline`, or an unreachable server all open the
downloads without waiting.

### Cramped seats

- Size and distance need little arm movement: while grabbing, stick left
  and right resizes and up and down pushes and pulls.
- Ray tilt aims from the lap: a bumper turns controller rays up 30 degrees.
- Recenter is a held stick click on either hand.
- One controller does everything; hands have the dock.

## Environments and comfort

The environment is Void or a 360 degree panorama, picked on the quick
bar's Environment tile (a picker with a thumbnail and the name of each,
the current one checked) or in Settings, and remembered (`view.env`, the
folder's id). Passthrough is a switch of its own on top
(`view.passthrough`): on, the real world fades in over the environment;
off, the environment comes back. Settings from before (`view.env` set to
`cinema` or `passthrough`) become Void, with passthrough on for the
second.

| Environment | What draws it | Cost |
|---|---|---|
| Void | nothing: the projection layer is left out in XR, a clear on the desktop | none |
| A panorama | one full-screen pass in the projection layer: the view direction, turned into the panorama's frame, looks up the equirectangular picture | one texture read per pixel |
| Passthrough on | XR: the projection layer's alpha with `ALPHA_BLEND`; desktop: a grey stand-in | a clear (XR) |

A 180 or 360 degree video takes the place of all three while it shows
(see 3D and 180/360 video).

`scene/environments.*` finds them. Each panorama is a folder with
`panorama.jpg` (equirectangular, 2:1, the middle of the picture ahead),
an optional `info.json` (name, `dim` 0.2 to 1, `yaw` in degrees, `order`,
author, source, licence) and an optional `thumb.jpg`, in
`share/manatee/environments/` (bundled) or
`$XDG_DATA_HOME/manatee/environments/` (added by hand; later Steam
Workshop items, in the same layout). A user folder with a bundled one's
id takes its place. Files in user folders are untrusted: the panorama is
only decoded as a JPEG (turbojpeg; under 64 MB, about 2:1, at most
32768 px high), `info.json` is read with limits on its size and every
field, and a folder that fails is left out of the list or, if it fails
to decode, falls back to Void with a notice. Folders without a thumbnail
get one made once in the cache (`environment-thumbs/`), from an eighth
size decode of the middle of the picture.

The panorama is drawn on a sphere at infinity: the lookup uses the
direction alone, so it always sits behind the screen and the panels and
has no parallax. Its mip level comes from derivatives that skip the
jump where the longitude wraps, so the seam shows no line. It is turned
with the room (`room()`) and by its own `yaw`.

`gfx/panorama.*` loads it: a worker reads and decodes the file, scaled
down by turbojpeg to at most 8192 px wide, and makes the mipmaps (a box
filter); the main thread uploads 8 MB strips per frame into an
`GL_SRGB8_ALPHA8` texture, so no frame stalls. On the Steam Frame an
8192x4096 picture decodes in 140 to 200 ms and its mipmaps take 50 ms on
one core (measured with the bundled ones; 4096 px takes 40 ms); peak
memory on the worker is about 300 MB, and the texture holds about 180 MB
with its mipmaps. 8192 px across 360 degrees is about 23 px per degree,
close to the Frame's display; 4096 px would look soft. Only one panorama
is loaded at a time: a switch fades the old one out (about 0.3 s), frees
it, loads the new one and fades it in.

The panorama shows at its `dim` (linear; the bundled ones 0.55 to 1), so
the screen stands out. With dimming on (Settings, `view.envdim`, the
default) it eases down to 40% of that over about a second while a film
plays, and back on pause or in the browser.

Six panoramas come with the app, from Poly Haven (CC0; authors and
sources in `NOTICE` and each `info.json`), as 8192x4096 JPEGs at quality
86, 44 MB in all: Night sky, Fireplace, Lakeside, Beach, Alps and
Meadow.

Passthrough comes from the `ALPHA_BLEND` blend mode, found at start in
`xrEnumerateEnvironmentBlendModes`. Without it the Passthrough tile is
disabled. Passthrough fades only the environment (0.16 s); the screen and
panels keep their size and brightness, and playback goes on.

Brightness (30 to 100% in steps of 10) and Night (a warm tint: green x0.80,
blue x0.58) multiply the video and every UI surface in linear light
(`TintPass`, a blend over the finished surface in an sRGB target). It
runs once each time a surface is drawn, into the same image, before the
image goes to the compositor. Both are
remembered (`view.brightness`, `view.night`).
`XR_KHR_composition_layer_color_scale_bias` could do the same in the
compositor for free; it is not on the Frame's list, so the pass stays.

Comfort checks against the 26 px per degree rule: UI panels keep at
least that density at any screen distance (the player's panels 32, so
their 20 px captions are 0.63 degrees). Browser text sits at 21 to 64 px on a
1920 px page; at the default screen (2.8 m wide at 2.4 m, about 61
degrees) that is 31 px per degree, so the smallest text is 0.66 degrees.
A small near screen (1.3 m at 1.25 m, 55 degrees) gives 35 px per degree
and 0.6 degrees. No screen is full white: pages use a near-black background;
Play buttons and focus rings are the brightest things. UI motion is
eased (0.15 to 0.26 s, no overshoot); follow glides cap near 20 degrees/s, and Pinned
trails the head by at most 15 degrees.

### Battery and idle

The desktop loop sleeps when nothing moves; a text field's caret blinks
for 5 s after the last edit and then stays lit, so an idle search screen
does no work and `wait-idle` settles. In XR an unchanged panel is submitted
again without acquiring its swapchain; in the void with nothing drawn in
the projection layer, that layer is not submitted at all. With
`XR_FB_display_refresh_rate` the app asks for the lowest offered rate that
is a whole multiple of the film's frame rate and at least 72 Hz (24 fps at
72 Hz), else 90 Hz, and tells mpv the rate (`display-fps-override`). The
rate the frames actually come at wins over what the runtime reports (see
Presenting frames in XR).

## One copy at a time

A start takes `instance.lock` in the settings folder (flock, with the
process id in it) before it opens the log files or the download queue.
If another copy holds it, the new one logs "Manatee is already running"
to stderr and exits with status 3; opening the launcher twice would
otherwise stack two screens. If the file cannot be opened at all, the
start logs that and goes on without the check. The background download service does not take it, and runs
with another `--config-dir` (scripted tests) have their own.

## Logs

Every run writes its log to `$XDG_STATE_HOME/manatee/manatee.log`
(the download service to `downloads.log` beside it, UxPlay's output to
`airplay.log`, kept the same way)
(`~/.local/state/manatee/`; `<config-dir>/logs` with `--config-dir`), at
info level, also when started from the Steam bar where stderr goes to the
journal. The last four runs stay as `manatee.1.log` to `manatee.4.log`; a
file stops at 8 MB. Lines carry seconds since start. The log names no
media titles, tokens or addresses. `airplay.log` is UxPlay's own output as
it prints it, which does include the phone's name, its device id and
addresses on the home network.

`MANATEE_FRAMELOG=1`, or `debug.framelog = true` in the settings file,
adds `frames.log` next to it (the previous run's in `frames.1.log`, up to
256 MB): one `F` line per XR frame with the display time and period,
shouldRender, time in `xrWaitFrame` and in the frame's own work, what was
drawn into the video swapchain (image, draw number, mpv position,
lateness), acquires and releases of it, the image the compositor holds,
whether the video layer went out, the GPU wait at release and mpv's
dropped frames. For each picture drawn, a `D` line follows a few frames
later with a checksum of two rows and, for the test clip
`media/frames-1080p.mkv` and `tools/fake_airplay.py`, the frame number
coded in its top rows (read back through a pixel buffer, so the log does
not stall the frame), and when it was drawn (`ms`, CLOCK_MONOTONIC).
`tools/framecheck.py` reads it (see testing.md).

## The old name

The app was called matinee. Before it touches its folders, every start
with the default folders (and `--migrate-only`, which then exits):

1. Stops, disables and removes the old unit `matinee-downloads.service`,
   if the old app wrote it, and stops an old download service that holds
   `$XDG_DATA_HOME/matinee/downloads.lock` (`background::retireOldName`).
2. Renames `$XDG_CONFIG_HOME/matinee`, `$XDG_STATE_HOME/matinee`,
   `$XDG_CACHE_HOME/matinee` and `$XDG_DATA_HOME/matinee` to `manatee`
   where only the old folder exists (`migrateOldDirs`, rename(2)). The
   folders hold everything: settings, the Jellyfin session and device id
   (so the server sees the same device), the Seerr link, the YouTube
   sign-in and Lounge pairing, the download store (in the cache folder),
   downloads on internal storage and the user's environments. A rename
   that fails (another file system) leaves that folder in use where it
   is, and the log says so. While an old app holds the old queue lock,
   nothing moves and its folders are used as they are for that run.

What happened goes in the log. Cards follow the same rule (see Volumes).

## Sleep and wake

`App::setLifecycle` takes Focused, Visible or Hidden. The XR front end maps
session states: FOCUSED is Focused; VISIBLE (a system menu over the app)
is Visible, which keeps playing but ignores input; everything below
(SYNCHRONIZED, IDLE, STOPPING: headset off or asleep) is Hidden, which
pauses and saves the position at once (`PlaybackSession` reports the
pause and writes `user_state`). Waking shows the controls over the paused
picture; it does not play by itself.

In XR, anything but Focused also fades the app out: the Steam button
(the system menu, the system passthrough) leaves the session VISIBLE,
where the screen and menus would still show but not work. `FocusFade`
(`scene/focus_fade.h`) waits 0.1 s, so a short loss does not flicker,
then eases `SceneFrame::shown` to 0 over 0.25 s, and back to 1 when focus
returns. Playback and sound go on. SteamVR has no
`XR_KHR_composition_layer_color_scale_bias`, so the compositor cannot fade
a quad layer: during the fade the front end draws every layer as last
shown (and the rays) into the projection layer, scales it, alpha
included, by `shown` (`SceneRenderer::fade`), and sends only that, with
ALPHA_BLEND where offered. Faded out it sends no layers at all (allowed in
any state; the frame loop keeps running) with ALPHA_BLEND, so the
runtime's own view shows: the room, or black without passthrough. The XR
app starts faded out and fades in on the first FOCUSED, a few seconds
after VISIBLE. The desktop never fades (its renderer ignores `shown`).

`XR_SESSION_STATE_LOSS_PENDING` (or the instance going away) tears
everything down: `App::suspend` notes what was playing and where, the app,
its decoder and surfaces are destroyed with the session and instance, and
the front end tries again every second. The new app opens the same item
paused at that position. The desktop maps window focus to Visible and
minimising to Hidden; `session lost` in a script runs the same teardown and
restart. Hidden for five minutes also closes the session with the phone's
YouTube app, if one is open (youtube.md, Link with TV code), and stops
UxPlay; both start again when the app is shown. A mirrored phone is let go
as soon as the app is hidden. The download queue lock is held by `main`, outside the app, so a
restart keeps it.

SIGTERM, SIGINT and SIGHUP end the run like a quit (both front ends check
`quitSignalled()`), so a close from Steam that sends a signal still saves
and hands the queue to the download service.

## Text in other scripts

Noto Sans covers Latin, Greek and Cyrillic. For Japanese, Chinese and
Korean, `FontSystem` splits text into runs by face: a character from
U+2E80 up that Noto Sans lacks goes to the first fallback that has it, and
spaces between such characters stay in the fallback run. Each run is
shaped by HarfBuzz with the whole string as context, so clusters stay byte
offsets and line breaking works across runs. Lines may break after any
Japanese or Chinese character.

The fallback per weight is Noto Sans CJK from the system when installed
(Regular, Medium, Bold), else the bundled subset
`assets/fonts/NotoSansCJKjp-Subset.otf`: about 14,000 characters (JIS X
0208, GB 2312, KS X 1001, Big5 level 1, kana, hangul jamo, punctuation),
2.8 MB, one weight, made bolder in FreeType for Medium and SemiBold.
`tools/make-cjk-subset.py` cuts it. Han characters use the Japanese
glyph forms; Chinese readers will notice small differences. The full font
for one weight would be about 16 MB.

Detail pages show the title in its own language (`OriginalTitle` from
Jellyfin, `originalTitle` and `originalName` from Seerr) under the English
one when they differ.

## Not done yet

- Headphone buttons have not been tried on the headset (Media buttons).
- Seerr's CSRF option (off by default) is not handled: with it on, POSTs
  would be refused.
