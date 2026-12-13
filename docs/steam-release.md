# Releasing on Steam

Manatee goes on Steam free, as a native Linux arm64 app for the Steam
Frame, built without YouTube (`-DMANATEE_YOUTUBE=OFF`, see
[steam-frame-deploy.md](steam-frame-deploy.md), The Steam build). This
page lists what has to be done by hand, in order, and how the build gets
there. Valve's pages change; check them at each step.

## The build

```sh
tools/steam-depot.sh            # BUNDLE=1 YOUTUBE=0 build, then dist-steam/
SKIP_BUILD=1 tools/steam-depot.sh   # lay out dist-steam/ from dist-aarch64/ again
```

`dist-steam/` is the whole depot: `manatee.sh` (the launch script, which
puts `lib/` on `LD_LIBRARY_PATH` and runs `bin/manatee`), `bin/`, `lib/`
(the bundled libraries), `libexec/uxplay`, `share/manatee/` (fonts,
panoramas, licences), and `LICENSE` and `NOTICE` at the top. The script
stops if the program still holds YouTube code or if `lib/` is empty.

`tools/steam/app_build.vdf` and `tools/steam/depot_build.vdf` upload it
with SteamPipe. Both carry placeholder IDs (App ID `1000000`, depot ID
`1000001`), marked `PLACEHOLDER`; put in the real ones before the first
upload. Upload from Linux, so the executable bits stay.

```sh
cd tools/steam
steamcmd +login ACCOUNT +run_app_build "$PWD/app_build.vdf" +quit
```

## Launching on the Steam Frame

What Valve documents (partner.steamgames.com/doc/steamhardware/steamframe
and its pages on loading games and custom engines):

- The Frame runs native Arm64 Linux builds. Custom engines target "Linux
  Arm64" and OpenXR (SteamVR is the runtime).
- The SteamOS Devkit Client's Title Upload takes a folder, a start
  command (the path to the program from that folder) and a runtime; for a
  Linux Arm64 program the runtime is "Steam Linux Runtime 3.0 ARM64
  (Sniper)".
- Text in a game's launch options is added after the command; on Linux
  `VAR=1 %command%` sets environment variables.

The launch option to set in Steamworks: executable `manatee.sh`,
arguments `--xr`, operating system Linux, and under Installation, Linux
Runtime, the Sniper (3.0) arm64 runtime. Without `--xr` Manatee looks for
a desktop window and does not start in the headset.

The release has two launch options, both running `manatee.sh`:

- **Standalone VR**: arguments `--xr`, the default launch option.
  Manatee is the scene app: all controller buttons, environments and
  passthrough, its own frame timing; nothing else runs beside it.
- **Overlay**: launch type "Launch SteamVR Overlay", arguments
  `--overlay` ([overlay.md](overlay.md)). Manatee floats over a game,
  SteamVR's room view or flat panels. It draws its own laser, uses only
  the trigger and grip, and acts on a hand only while it points at
  Manatee (a game still sees those presses), has no environments or passthrough switch (the background
  dim darkens what is behind), and shares the compositor's frame rate
  with the scene app.

Add the overlay option once overlay mode has passed the checks in the
headset.

Not yet known, to check with a devkit upload before the first Steam
build:

- Where Steamworks marks a launch option or depot as arm64 (the pages
  name no such field) and whether the runtime can be left out for a
  native arm64 app. Manatee has only run outside any container so far
  (from SSH and from a desktop launcher).
- Inside the Sniper container: that the bundled libraries load next to
  the container's (the program needs glibc 2.38; the container should use
  SteamOS's newer glibc), that the OpenXR loader finds SteamVR, that
  microSD cards under `/run/media` are visible to Files and downloads, and
  that the app can listen on UDP 5353 beside avahi-daemon and UxPlay
  reaches the app's unix socket (AirPlay announcing, see
  architecture.md).
- Background downloads run from a systemd user unit that the app writes,
  pointing at `manatee.sh` in the install folder. It runs outside Steam
  and its container. Check that this is allowed and that it survives an
  update (the path stays, the files change under it).
- Whether the store page needs the VR flags set (VR Only, Steam Frame,
  tracked controllers) for the Frame to list it, and how the Frame
  compatibility review treats an app with no game controller glyphs.

## Steps that need a person

1. **Steamworks account.** Sign up at partner.steamgames.com as an
   individual: legal name and address, bank details for payouts (needed
   even for a free app), the tax interview (a W-9 for a US person, a W-8BEN
   otherwise) and the identity check. Approval can take a few days.
2. **Steam Direct fee.** Pay the US$100 app credit for one App ID. It is
   not refunded for a free app (it comes back only after US$1,000 of
   sales). A new account must wait 30 days after paying before it can
   release its first app; use the time for the store page and the build.
3. **App ID and depot.** The fee gives an App ID. In App Admin, add a
   depot for Linux (arm64 if offered), put the IDs in
   `tools/steam/*.vdf`, and add the launch option above. Leave the default
   branch unpublished until the build passes review.
4. **Upload.** Run `tools/steam-depot.sh`, then SteamPipe as above. Set the
   build live on a private branch, install it on the Frame from Steam and
   check it starts in the headset, plays a file, signs in to Jellyfin and
   reads a microSD card.
5. **Store page.** Fill in the description, the assets below, the
   screenshots (at least five, 1920x1080 or larger, 16:9), the system
   requirements and the content survey. Developer and publisher are free
   text fields: the name to show as the maker (a real name or a name chosen
   for the work; the legal name stays private). Submit the page for review
   (a few business days).
6. **Coming soon.** Once the page passes it can go public as Coming soon.
   It must be visible for at least two weeks before release.
7. **Free.** Set the app to free (no price, no package with a price) in
   the pricing and packages section, so it releases as free to play.
8. **Build review.** Submit the build for review; Valve checks that it
   runs and matches the page. The Steam Frame compatibility review
   (performance, controllers, no warnings) follows on its own schedule and
   sets the Frame badge.
9. **Release.** Press release on the partner site after both reviews pass
   and the two weeks are over.

## Licences: still to do

- **Source offer.** The bundle carries GPL parts (libavcodec built with
  GPL options, libmpv and other Debian libraries, UxPlay). `NOTICE` holds
  the written offer of their source for three years and points at the
  Debian and FFmpeg archives. Check before release that the Manatee
  source at the address in `NOTICE` is public and matches the build
  (tag the release), and keep the FFmpeg release archive and
  `patches/ffmpeg/` for that tag.
- **Licence review.** Read through
  `share/manatee/licenses/debian/packages.txt` for any licence that rules
  out distribution on Steam, and decide whether a GPL program as a whole
  (MIT code linked with GPL libraries) needs the store page to say so.
- **Codec patents.** The bundled libavcodec decodes H.264, HEVC and other
  patented formats. Check what applies to a free download and whether to
  rely on the headset's hardware decoder only.
- **Store art.** Screenshots must show only material that may be shown:
  the demo library in [demo-library.md](demo-library.md) and its credits.

## Store assets still to make

Sizes from Valve's store asset page (partner.steamgames.com/doc/store/assets);
check them again before making the art. Capsules show the logo and art
only; no quotes or prices.

| Asset | Size |
|---|---|
| Header capsule | 920 x 430 |
| Small capsule | 462 x 174 |
| Main capsule | 1232 x 706 |
| Vertical capsule | 748 x 896 |
| Page background (optional) | 1438 x 810 |
| Library capsule | 600 x 900 |
| Library header | 920 x 430 |
| Library hero | 3840 x 1240, PNG |
| Library logo | 1280 wide and/or 720 tall, PNG with transparency |
| App icon | 184 x 184, JPG |
| Shortcut icon | 256 x 256, PNG or ICO (from `assets/icons/manatee.svg`) |
| Trailer | at least one, MP4, 1920x1080 or larger; from the headset or `--headless` runs with the demo library |

The screenshots come from `--headless` runs against the demo library
(see [demo-library.md](demo-library.md), Screenshots).
