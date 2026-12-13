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
| Controller buttons | all of them (A, B, Y, grip, sticks) | none: the SteamVR laser only |
| Environments, passthrough switch | yes | no: the void, or whatever runs behind |
| Frame rate and timing | its own frames, timed to the display | shares the compositor with the scene app; no display timing for video |
| Moving the screen | grip, grab bar, corners, turn rings | grab bar, corners, turn rings (the laser's trigger) |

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
  void is 0.
- Panels are premultiplied (`VROverlayFlags_IsPremultiplied`); the video
  ignores alpha.
- A surface that is not in the scene this frame is hidden.

A texture goes to SteamVR (`SetOverlayTexture`, `TextureType_OpenGL`,
from the app's EGL context on Zink) only after the app drew into it, so
an unchanged panel costs nothing. SteamVR copies the texture into
Vulkan images of its own when it is submitted, so the app can draw the
next frame into it at once. The loop waits on `WaitFrameSync`, once per
compositor frame.

`MANATEE_OVERLAY_FLIP=1` turns every texture (and the mouse) upside down,
in case the default row order is wrong on the headset.

## Input

Overlay mode is laser only. The SteamVR laser is the pointer: every
overlay that takes hits takes mouse input (`VROverlayInputMethod_Mouse`,
mouse scale = its texture size) with
`VROverlayFlags_MakeOverlaysInteractiveIfVisible`, so the laser works
whenever Manatee shows, not only with the dashboard open. Mouse events
give a point on an overlay; the front end turns it into the app's mouse
pointer: a ray from the controller that sent the event (or the head)
through that point on the layer, so the app's own hit test finds what
the laser touches. Events from all overlays are handled in the order
they happened (`eventAgeSeconds`). The trigger selects; smooth scroll
events (the thumbstick on the laser) are the wheel. SteamVR draws the
laser and its dot, so the app's rays and cursors are not drawn.

While the trigger is held the ray stays fixed to the controller as it
was at the press, from the controller's pose predicted for the frame
(`GetDeviceToAbsoluteTrackingPose`). Mouse events lag the overlay as it
moves, and steering a drag by them made the screen shake.

A panel takes the laser only in its box (`Layer::interactive` and the
hit box, sent as `SetOverlayIntersectionMask`), so the room above the
controls for scrub previews does not cover the screen, and a panel that
takes no hits takes no laser. The header does not say which edge mask
rectangles are measured from: they are taken from the top;
`MANATEE_OVERLAY_MASK=bottom` measures from the bottom edge, `=off`
leaves the masks out. `ComputeOverlayIntersection` ignores masks, so
this could not be found out from SSH.

SteamVR moves an overlay itself while the thumbstick is held with the
laser on it. Putting the screen back each frame fought that move and made
it shake, so the screen now takes it: each frame the front end reads the
screen's transform back, and if SteamVR changed it, the new position
(turned from SteamVR's standing universe into the seated one) becomes
the screen's place (`App::screenMovedTo`), facing the viewer from there,
with the panels and handles following. Other overlays are still put
back. The log says `overlay screen: moved by SteamVR (by N), taken as
the screen's place`.

### Moving and sizing the screen

The handles are the same as in the standalone mode (see ui.md,
Handles): the grab bar under the screen, the bracket at each corner and
the turn arc beyond it. The front end shows each one as a small overlay
of its own on top of the layers, drawn from the scene's overlay shapes
(`overlayCards`), so the laser can take it; each reaches 1.2% of its
distance past the shape, since a thin pill is hard to hit. A card is
drawn again only when what it shows changes. Holding the trigger on the
grab bar and moving the hand moves the screen, as squeeze does in the
standalone mode: the ray follows the controller pose, and moving the
hand toward or away from the screen pulls or pushes it. The brackets
resize and the arcs turn as in the standalone mode. Dragging the picture
itself also moves it, as before.

### Controller buttons

`IVRInput` is still set up (`share/manatee/openvr/actions.json`, Frame
controller bindings: A, B, Y, grip, the sticks), but on the Frame no
action ever reaches the overlay app. The scene app is `vrlink.client`
even with no game running, and it keeps the buttons: every action is
"not active". In one run the actions were active for the first 60 ms and
went inactive as soon as Manatee's overlays showed, so the laser mode
that `VROverlayFlags_MakeOverlaysInteractiveIfVisible` turns on may be
what takes them. Asking for them at overlay global priority
(`k_nActionSetOverlayGlobalPriorityMin`) while the laser was on Manatee
did not make them active either, and it made the claim flicker on and
off every 10 to 100 ms: claiming seems to take the controller from
SteamVR's own laser, the laser drops, the overlay gets a mouse leave,
the claim ends, the laser comes back. So nothing is claimed. For tests,
`MANATEE_OVERLAY_CLAIM=hover` claims while the laser is on Manatee and
`=always` all the time. The log still says whether any button arrived:

```
overlay: scene app now vrlink.client
overlay input: back is not active (scene app vrlink.client, not claimed)
overlay input: no controller button reached the overlay app this run
```

### By laser alone

Every page works with the laser alone. The dock shows on every page and
with the player's controls, not only for tracked hands. Menu opens the
quick bar, and in overlay mode its first row holds Void and Close; Close
quits. In the player, a click on the picture shows the controls and the
dock; there the dock's Back closes an open picker, else leaves the
player at once (it never just hides the controls, as B does first).
On the library pages it closes the topmost thing as B does.

## The void

A black overlay 40 m ahead of the head and 400 m wide, so it fills the
view (78 degrees each way), sorted behind everything (sort order 0; the
screen, panels and handles sort from 1, in layer order). It is placed in
the world each frame at the head's predicted pose. It used to be fixed to
the headset (`SetOverlayTransformTrackedDeviceRelative`, 10 m ahead), and
then SteamVR drew it over the screen whatever its sort order: the screen
dimmed and then went black as the void came up. The log names each
overlay's sort order when it first shows (`overlay screen: shown, sort
order 1, ...`) and the void's at start. Its alpha is the quick bar's Void tile: Off, 25, 50, 75
or 100%. It starts off each run and is not saved. Its texture is set from
memory (`SetOverlayRaw`), so it does not depend on the GL path. In overlay
mode the Void tile takes the place of Environment and Passthrough on the
quick bar, and no panorama is loaded.

## Other things

- `VREvent_Quit` ends the run with `AcknowledgeQuit_Exiting`; SIGTERM,
  SIGINT and SIGHUP end it as in the other modes.
- The headset going off (`VREvent_TrackedDeviceUserInteractionEnded`)
  pauses as Hidden does in the OpenXR mode; on again resumes focus.
- Scripts work: `point`, `down`, `up` and `click` act as the laser on
  the screen, keys go in as keys, `quit` quits. `shot` is not supported.

## Quitting

Close on the quick bar, a script's `quit`, `VREvent_Quit` and the quit
signals all end the loop the same way: the app shuts down (each surface
destroys its overlay), the void goes, then `VR_Shutdown`.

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
in the right place, laser clicks, curved screens, the void, and buttons
with and without a game running.

## Not done yet

- No environments or panoramas: there is no projection layer. The void is
  the only thing behind the screen besides what SteamVR shows.
- The app's rays and cursors are not drawn (SteamVR draws its laser).
- The handles show only after the laser has moved on the screen, as in
  the standalone mode; SteamVR's own grab bar is always there.
- Haptics (the tick when turning the screen) are not played.
- No 3D, in either mode: the app has no side-by-side or top-bottom video
  layout yet. When it gets one, the screen overlay can take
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
