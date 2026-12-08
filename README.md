# matinee

A native VR media player for the Valve Steam Frame. It browses and streams a
Jellyfin library on a screen you grab, resize and curve by hand, with
TV-style pages and controls that stay out of the way. Movies and shows
download to internal storage or a microSD card and play with no network,
from the same pages. With Seerr linked, search, discovery rows and
requests sit in the same pages as the library. Each library can set a
default audio and subtitle language (Japanese audio for anime, say). A
YouTube tab searches, plays and downloads YouTube videos through yt-dlp,
with or without a Jellyfin server.

With AirPlay on (Settings), an iPhone or iPad can mirror its screen to
matinee through UxPlay, which runs as a separate program.

Plane mode keeps the screen steady when tracking drifts or drops out in a
moving vehicle. The screen sits in a void or in a 360 degree panorama (six
come with it; more can be added as folders), with passthrough to the room
around you on top.

It runs in OpenXR, or on a normal desktop with the mouse standing in for a
controller.

## Build

Needs CMake, Ninja, a C++20 compiler and the development files for mpv,
FreeType, HarfBuzz, libpng, libjpeg-turbo, libwebp, zlib, libcurl, SQLite,
nlohmann-json, EGL, SDL3 and the OpenXR loader.

```sh
cmake -S . -B build -G Ninja
ninja -C build
./build/matinee_tests
```

`-DMATINEE_YOUTUBE=OFF` builds without the YouTube features, as the Steam
build does ([docs/steam-frame-deploy.md](docs/steam-frame-deploy.md)).

## Run

```sh
./build/matinee                      # library (sign in on first run)
./build/matinee movie.mkv            # play a file
./build/matinee --xr                 # OpenXR
./build/matinee --offline            # downloads only, no network at all
./build/matinee --help
```

Sign-in asks for the server address, then shows a Quick Connect code to
approve from another signed-in Jellyfin app. The next step links Seerr
with the same Jellyfin account (no password, no second approval); it can be
skipped and done later from the Requests tab. Under Advanced, both steps
take an optional local address for the home network; it is used while it
answers as the same server, and the public one otherwise. Settings (the
gear on the home page) changes the addresses later and shows which one is
in use; it also holds the accent color, screen placement and each
library's default languages.

Paste media URL on the Downloads tab plays or downloads a video by its address.
Downloads carry on after matinee closes, in `matinee --download-service`
(Settings, Downloads turns it off).

The log goes to `$XDG_STATE_HOME/matinee/matinee.log` (the last five runs
are kept), the download service's to `downloads.log` beside it, and
UxPlay's output to `airplay.log`.

Desktop controls: the mouse is the controller ray (left click selects,
left drag scrolls the library like a finger, left drag on the picture
moves the screen, drag just outside a corner to resize, drag the arc
beyond a corner to turn the screen (double-click it to level it), the
wheel scrolls, and pushes and pulls while dragging the screen). Right drag
looks around. Arrow keys navigate, Enter selects, Esc goes back, Space
plays or pauses, R recenters, M or Tab shows the controls (the quick bar
while browsing). The quick bar holds the environment picker,
passthrough, brightness, night, curve, placement and plane mode.

`tools/make-test-clips.sh` writes test clips into `media/`.

## Docs

- [docs/requirements.md](docs/requirements.md): what the app must do
- [docs/architecture.md](docs/architecture.md): how the code is laid out
- [docs/ui.md](docs/ui.md): design tokens, widgets, hover, focus and press
- [docs/testing.md](docs/testing.md): scripted runs, screenshots, measurements
- [docs/steam-frame-target.md](docs/steam-frame-target.md): what the headset offers
- [docs/steam-frame-deploy.md](docs/steam-frame-deploy.md): building for the headset and what to check on it
- [docs/youtube.md](docs/youtube.md): YouTube and media URLs through yt-dlp
- [docs/roadmap.md](docs/roadmap.md): what is planned and what is still unproven
- [docs/youtube.md](docs/youtube.md): the YouTube tab, yt-dlp and videos by address

## Licence

MIT, see [LICENSE](LICENSE). The bundled Noto fonts carry their own licences
in `assets/fonts/`. The headset build includes UxPlay (GPL-3) as a separate
program; see [NOTICE](NOTICE).
