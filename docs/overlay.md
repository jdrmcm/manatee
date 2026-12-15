# Overlay mode

`--overlay` runs Manatee as a SteamVR overlay app (OpenVR,
`VRApplication_Overlay`) instead of an OpenXR scene app. The screen and
the panels float over whatever else runs: a VR game, SteamVR's room view
with passthrough, flat app panels. Both modes stay: the Steam release
has two launch options, standalone VR (`--xr`) and the overlay
(`--overlay`, "Launch SteamVR Overlay").

| | Standalone (`--xr`) | Overlay (`--overlay`) |
|---|---|---|
| Other apps alongside | no: Manatee is the scene app | yes: games, the room view, flat panels |
| Controller buttons | all of them (A, B, Y, grip, sticks) | trigger and grip only, while the hand points at Manatee (Manatee's own laser); Back and Menu on the dock, Quit across from it |
| Environments, passthrough switch | yes | no: the background dim, or whatever runs behind |
| Frame rate and timing | its own frames, timed to the display | shares the compositor with the scene app; no display timing for video |
| Moving the screen | grip, grab bar, corners, turn rings, stick push and pull | grip, grab bar, corners, turn rings; the stick (while moving) pushes and pulls |

```sh
~/manatee/app/manatee.sh --overlay --verbose --mute
```

The code is `src/platform/overlay/overlay_frontend.cpp`. It drives the
same `App` as the other front ends.

## OpenVR

The program includes Valve's `openvr.h` (SDK 2.15.6, BSD-3, in
`third_party/openvr/`) and loads `libopenvr_api.so` with `dlopen` at
start: first by name, then `/usr/lib/libopenvr_api.so` and
`/opt/steamvr/bin/linuxarm64/libopenvr_api.so`. On SteamOS the first two
are SteamVR's own copy, so the bundle carries no OpenVR library. The
inline helpers in `openvr.h` (`VR_Init`, `VROverlay()`) are not used; the
front end looks up `VR_InitInternal2` and `VR_GetGenericInterface` itself.
CMake builds it with `MANATEE_OVERLAY` (on by default; it needs only the
header).

The head the app sees is the HMD's pose moved to the point between the
eyes (the midpoint of the two `GetEyeToHeadTransform` offsets): the HMD
device origin need not sit there, and the screen faces this point. The
log shows the offsets once at start (`overlay: eyes at L(...) R(...)
from the head pose; midpoint offset (...)`).

## Layers as overlays

Every surface the app asks for (`SurfaceFactory::createSurface`) is an
overlay with one GL texture. Each frame the layers of the `SceneFrame`
are placed as overlays in SteamVR's seated universe:

- A quad layer is a flat overlay at the layer's pose, as wide as the
  layer. The texel aspect makes its height match.
- A cylinder layer is the same overlay with curvature
  `width / (2 pi radius)`, placed at the middle of its surface (the
  layer's pose is the cylinder's axis).
- Sort order follows the layer order, back to front, starting at 1. The
  background dim is 0.
- Panels are premultiplied (`VROverlayFlags_IsPremultiplied`); the video
  ignores alpha.
- A surface that is not in the scene this frame is hidden.

A texture goes to SteamVR (`SetOverlayTexture`, `TextureType_OpenGL`,
from the app's EGL context on Zink) only after the app drew into it, so
an unchanged panel costs nothing. SteamVR copies the texture into
Vulkan images of its own when it is submitted, so the app can draw the
next frame into it at once. The loop waits on `WaitFrameSync`, once per
compositor frame.

`MANATEE_OVERLAY_FLIP=1` turns every texture upside down,
in case the default row order is wrong on the headset.

## Input

Overlay mode reads the controllers itself and draws its own laser, as
WayVR (formerly WlxOverlay-S) does. SteamVR's laser is never used: no
overlay sets `VROverlayFlags_MakeOverlaysInteractiveIfVisible`, and all
of them take input method None. That flag turned on SteamVR's laser
mode, which took the controllers and the focus from the game: the game
got no input, or paused whenever the laser came near Manatee.

### Pointing

Each frame, each hand's aim pose (an `IVRInput` pose action on
`openxr_aim`, predicted for the frame) gives a ray. Once the aim pose
has been seen, its offset from the raw controller pose is kept; when the
aim pose is missing for a moment, the raw pose with that offset stands
in, so the ray never jumps between the two. Only before the aim pose has
ever been seen is the raw pose used as it is. The log names the source
when it really changes (`overlay input: right hand aims from the aim
pose (IVRInput)`).

The ray is tested against the part of each overlay that takes hits, the
panel boxes and the handles included, in the app's own geometry
(`OverlaySurface::rayHits`). A hand points at Manatee inside that area
grown by 3% of the distance to it, and stops only outside one grown by 8%, 0.3
s after the last hit; where the app's cursor (from its filtered ray) is
on Manatee, the hand points at it too, so the trigger always counts
where the cursor shows. Only a press that starts while the hand points
counts, and it keeps the hand going until the release, so a drag does
not drop at the edge, and a button already held in a game does nothing
when the hand sweeps across Manatee. The log says `overlay input: right
hand points at Manatee` and `... points away`.

While a hand points at Manatee (or holds a drag) it is a controller
pointer, as in the standalone mode, and goes through the same path:
hover, clicks, drags, handles, click stability, and the ray filters and
eased drag (architecture.md, Input). The app filters the ray once and
draws the laser and its cursor from it, so beam, dot and the dragged
screen move together in the same frame. Ray tilt is off here: the ray
must be the one the pointing test uses.

The laser is 6 mm wide and a little brighter than the standalone ray. It
starts 8 cm past the controller and fades in over the next 20 cm, so
nothing is drawn at the hand or near the eyes. It is five pieces, each a
small overlay that turns about its own axis toward the eye from the
closest point on it (`overlayCards`; with the eye on the axis it takes a
fixed side), so a long beam does not warp where it passes near the head.
It does not fade while the hand rests, and fades in and out over about
60 ms as the hand starts and stops pointing.

### Controller buttons

Only the trigger and grip, through `IVRInput` at normal priority
(`share/manatee/openvr/actions.json`, bindings for the Frame controller
in `bindings_frame_controller.json`): the trigger selects (its pull, with
the same hysteresis as the standalone mode), grip grabs the screen. The
stick counts only while a hand holds a press it started on Manatee, and
then only its up and down, which push the screen away and pull it closer
while that press moves the screen (grip on it, or the trigger on the
grab bar), as in the standalone mode; no sideways resize, no navigation.
A, B, Y, stick clicks and the stick at any other time are left to the
game: moving in a game kept setting them off. Back and Menu are on the dock,
and Quit across from it. Each hand counts only while it points at Manatee or holds a
press it started there; otherwise it is ignored. The log says each press
acted on, and presses ignored at most every 5 s.

The game still sees the presses Manatee acts on. `MANATEE_OVERLAY_CLAIM=point`
(a test, off by default) asks for the action set at overlay global
priority (`k_nActionSetOverlayGlobalPriorityMin`) while a hand points at
Manatee; the log says when the claim starts and ends and whether each
hand's grip stays "active" under it.

### Moving and sizing the screen

The handles are the same as in the standalone mode (see ui.md,
Handles): the grab bar under the screen, the bracket at each corner and
the turn arc beyond it, each a small overlay of its own drawn from the
scene's overlay shapes. Each reaches 1.2% of its distance past the
shape for the pointing test, since a thin pill is hard to hit. A card is
drawn again only when what it shows changes, and keeps its overlay and
sort order by its group, so handles coming and going do not move the
others. Trigger on the grab bar, or grip anywhere on the screen, moves
it: the screen follows the ray and keeps its distance, and the stick up
or down pushes or pulls it. The brackets resize and the arcs turn.

SteamVR used to move the screen itself with the thumbstick while its
laser was on it, and the app took those moves. With input method None
on every overlay SteamVR no longer moves them, so that code is gone. A
SteamVR recenter (`VREvent_SeatedZeroPoseReset`) recenters the app, as a
change of LOCAL space does in the standalone mode, and sets every
overlay's transform again.

### By laser alone

Every page works with the trigger alone. The dock shows on every page
and with the player's controls, not only for tracked hands. Menu opens
the quick bar, and in overlay mode its first row holds Background dim.
A red Quit button (a power sign and "Quit") shows with the dock, under
the lower right corner across from it. Holding the trigger on it for
0.5 s quits; a lighter red fills the pill from left to right while it
is held, and letting go early or moving off drains it. A plain click
does nothing. It mirrors the dock: flush with
the screen's right edge, pushed out past the quick bar by the same rule
as the dock on the left; the tracking badge, when it shows, goes under it. In the player, a click on the picture shows the
controls and the dock; there the dock's Back closes an open picker, then
the comments, then Up Next, then leaves the player (it never just hides
the controls, as B does first in the standalone mode). On the library
pages it closes the topmost thing, as B does there.

## Background dim

A black overlay 40 m ahead of the head and 400 m wide, so it fills the
view (78 degrees each way), sorted behind everything (sort order 0; the
screen, panels and handles sort from 1, in layer order). It is placed in
the world each frame at the head's predicted pose. It used to be fixed
to the headset (`SetOverlayTransformTrackedDeviceRelative`, 10 m ahead),
and then SteamVR drew it over the screen whatever its sort order: the
screen dimmed and then went black as the dim came up. The log names each
overlay's sort order when it first shows (`overlay screen: shown, sort
order 1, ...`) and the dim's at start (`overlay dim: ready, sort order
0`). Its alpha is the quick bar's Background dim tile: Off, 25, 50, 75
or 100%. It starts off each run and is not saved. Its texture is set
from memory (`SetOverlayRaw`), so it does not depend on the GL path. In
overlay mode the Background dim tile, as wide as the row, takes the
place of Environment and Passthrough on the quick bar, and no panorama is loaded.

## Other things

- `VREvent_Quit` ends the run with `AcknowledgeQuit_Exiting`; SIGTERM,
  SIGINT and SIGHUP end it as in the other modes.
- The headset going off (`VREvent_TrackedDeviceUserInteractionEnded`)
  pauses as Hidden does in the OpenXR mode, once it has stayed off for
  3 s; on again resumes focus. The sensor reports "off" for half a second
  now and then while the headset is worn, and Hidden also drops an
  AirPlay phone and reconnects the Jellyfin cast session.
- Scripts work: `point`, `down`, `up` and `click` act as the laser on
  the screen, keys go in as keys, `quit` quits. `shot` is not supported.

## Quitting

Quit (pressed twice), a script's `quit`, `VREvent_Quit` and the quit
signals all end the loop the same way: the app shuts down (each surface
destroys its overlay), the dim overlay goes, then `VR_Shutdown`.

## What is tested

From an SSH shell on the Frame (SteamVR 2.19.5, December 2026), with no
one in the headset:

- `VR_Init` as an overlay app works with the system's
  `libopenvr_api.so`; SteamVR offers `IVRSystem_026`, `IVROverlay_028`
  and `IVRInput_011`, and gives the app the key
  `system.generated.manatee`.
- All overlays are created, and GL textures from the EGL context on Zink
  are accepted: SteamVR's client log shows "Created remote Vulkan image
  ... format 43" and "Created remote GL texture ... format 35907" for each,
  with no errors. The browser overlay shows.
- SteamVR loads the action manifest and the Frame controller bindings.
  With no scene app the actions are active; with `vrlink.client` as the
  scene app they are not active. Whether presses reach the app needs a
  person in the headset.
- A script's `quit` ends the run with `VR_Shutdown`, with no manatee
  process left.
- In the headset: laser clicks on most panel buttons work. No
  controller button reached the app, also when claimed (see Controller
  buttons).

Still to check in the headset: that the screen shows the right way up and
in the right place, laser clicks, curved screens, the background dim, and buttons
with and without a game running.

## Not done yet

- Controllers only: without a tracked controller (hand tracking, or a
  controller that lost tracking) there is no pointer. The Steam menu
  still closes Manatee.

- No environments or panoramas: there is no projection layer. The background dim is
  the only thing behind the screen besides what SteamVR shows.
- The handles show only after the laser has moved on the screen, as in
  the standalone mode; SteamVR's own grab bar is always there.
- A game also sees the presses Manatee acts on (see Controller buttons).
- Haptics (the tick when turning the screen) are not played.
- No 3D and no 180/360: these videos show the left eye's picture on the
  flat screen, in its right shape (180/360 as the stretched
  equirectangular picture). For 3D, the screen overlay could take
  `VROverlayFlags_SideBySide_Parallel` (or `_Crossed`). OpenVR has no
  top-bottom flag; a top-bottom film would need its halves copied side
  by side first.
- Mipmaps: SteamVR makes its own for overlay textures (the compositor
  log counts them, "Overlay mips ... built"), so the app does not.
- Brightness, Night and the fade without focus are drawn by the app as
  in the OpenXR mode; `SetOverlayColor` could do some of that for free.
- The headset view binding: SteamVR logs "frame_hmd has no configured
  binding". The app needs nothing from the headset's own buttons.
- Display timing comes from mpv alone (as on the desktop): there is no
  predicted display time for overlays.
- The Steam launch option "Launch SteamVR Overlay" is not set up yet (see
  steam-release.md).
