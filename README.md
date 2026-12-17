# Manatee

A VR media player for the Steam Frame. Browse and play your Jellyfin
library on a big screen you can move, resize and curve, download films for
offline viewing, and request new ones through Seerr. It also plays local
files, mirrors an iPhone over AirPlay, and has a YouTube tab in source
builds.

## Build

Needs CMake, Ninja, a C++20 compiler and the development files for mpv,
FFmpeg, FreeType, HarfBuzz, libpng, libjpeg-turbo, libwebp, zlib, libcurl, SQLite,
libdbus, nlohmann-json, EGL, SDL3 and the OpenXR loader.

```sh
cmake -S . -B build -G Ninja
ninja -C build
./build/manatee_tests
```

Add `-DMANATEE_YOUTUBE=OFF` to build without YouTube, as the Steam build
does.

## Run

```sh
./build/manatee              # library
./build/manatee movie.mkv    # play a file
./build/manatee --xr         # in VR
./build/manatee --overlay    # as a SteamVR overlay over other VR apps
./build/manatee --help
```

Without `--xr` it runs in a desktop window, with the mouse as the
controller.

## Docs

See [docs/](docs/), starting with [usage](docs/usage.md) and
[architecture](docs/architecture.md). Building for the headset is in
[steam-frame-deploy](docs/steam-frame-deploy.md).

## Licence

MIT, see [LICENSE](LICENSE). Bundled parts carry their own licences; see
[NOTICE](NOTICE).
