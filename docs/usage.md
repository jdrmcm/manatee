# Using Manatee

## First run

With no server set up, Manatee opens on a welcome page with four ways
in: sign in to Jellyfin, play files on the headset, paste a media URL,
or mirror an iPhone over AirPlay. Later, home shows the same choices
until a server is signed in, and Settings, Server, Jellyfin signs in.

Files lists the Videos folder in the home folder and any microSD card or
USB drive. A file plays as it is, with no server. Pointing at a video
shows a picture from the middle of it.

## Sign-in

Sign-in asks for the server address, then shows a Quick Connect code to
approve from another signed-in Jellyfin app. The next step links Seerr
with the same Jellyfin account (no password, no second approval); it can be
skipped and done later from the Requests tab. Under Advanced, both steps
take an optional local address for the home network; it is used while it
answers as the same server, and the public one otherwise. Settings (the
gear on the home page) changes the addresses later and shows which one is
in use; it also holds the accent color, screen placement and each
library's default languages.

## Downloads

Paste media URL on the Downloads tab plays or downloads a video by its
address. Downloads carry on after Manatee closes, in
`manatee --download-service` (Settings, Downloads turns it off).

## 3D and 180/360 video

Manatee plays side-by-side and top-bottom 3D on the screen, and 180 and
360 degree video (equirectangular, flat or 3D) all around you. It finds
the kind from the file's own 3D mark or from the file name: `_180_LR`,
`_180x180_3dh`, `_360_TB`, `VR180`, `3D.HSBS`, `3D.HOU` and the like. A
title that only holds 180 or 360 stays flat.

A name that only mentions VR or a headset counts as 180 when the picture is
twice as wide as high.

When it guesses wrong, press the goggles button at the right end of the
player controls. Video type switches between Flat, 180° and 360°, for any
video, and works out the 3D from the picture's shape; the 3D switch under
it changes that. Swap eyes is for files with the right eye first, and
Half-size pictures for flat 3D that looks too wide or too narrow. Manatee
remembers the pick for that file; Auto forgets it.

While a 180 or 360 video plays, Recenter turns it to face you, and a
click anywhere shows or hides the controls. Screen shape, placement,
environment and passthrough wait until it ends. Text subtitles float in
front of you; picture subtitles (Blu-ray, DVD) do not show.

In overlay mode all of these show the left eye's picture on the flat
screen. Fisheye video is not supported.

## Desktop controls

The mouse is the controller ray:

- Left click selects. Left drag scrolls the library like a finger, and
  on the picture it moves the screen.
- Drag just outside a corner to resize. Drag the arc beyond a corner to
  turn the screen; double-click it to level it.
- The wheel scrolls, and pushes and pulls while dragging the screen.
- Right drag looks around.
- 3D video shows the left eye's picture.

Arrow keys navigate, Enter selects, Esc goes back, Space plays or pauses,
R recenters, M or Tab shows the controls (the quick bar while browsing).
The view menu under the screen ends with Reset screen, which brings a
screen made tiny or left somewhere odd back to its default size and
place; for six seconds after, the same tile undoes it.

## Media keys and headphones

Play/pause, next and previous on Bluetooth headphones and on a keyboard
control the video. Next goes to the next episode or the next video a phone
queued. Previous goes back to the start, or to the one before when pressed
near the start. Stop pauses. Headphone buttons are not yet tried on the
headset.

## Logs

The log goes to `$XDG_STATE_HOME/manatee/manatee.log` (the last five runs
are kept), the download service's to `downloads.log` beside it, and
UxPlay's output to `airplay.log`.

## Test clips

`tools/make-test-clips.sh` writes test clips into `media/`.
