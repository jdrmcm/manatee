# Roadmap

Nothing here is built. The lists are in rough order of use.

## Check first

These exist but have not been proven on real hardware or servers.

- Seerr search, requests and discovery rows against a real Seerr. Sign-in
  has worked once; the rest has only met `tools/fake_seerr.py`.
- The fuller detail and person pages against a real Jellyfin and Seerr:
  the box set found by its TMDB collection id, chapter pictures, extras,
  people's birth places, and Seerr's ratings, recommendations and person
  answers. Only the fakes have served them.
- On the Frame: the player's smaller panels (32 px per degree) at a
  small, the default and a huge screen, and Reset screen with its Undo
  (steam-frame-deploy.md, Checks 11 and 12).
- On the Frame: the turn arc's smaller card (a large card used to show
  over the picture near the corners), and rows and pills that grow under
  the ray without losing their sides.
- 3D and 180/360 video in a headset; only the desktop mode has shown them.
  Check that each eye gets its own picture (flat and curved), that the
  picture is the right way up, that a 180/360 video holds still when the
  head turns and shows no stale frames, the distance of the controls and
  subtitles, and the frame rate at 4K and above.
- Downloads to a real microSD card.
- Battery drain per hour of playback.
- Plane mode on a real trip.
- yt-dlp and Deno inside Manatee on the Frame: an update from Settings,
  and a YouTube video streamed and downloaded there. The aarch64 builds
  themselves run on the Frame and resolve 1080p60 H.264 with AAC.
- The YouTube pages on the Frame, and a stream left paused for hours (the
  reopening has only run with addresses made to expire early).
- YouTube comments on the Frame with the stick and the pointer, and the
  Downloads tab's size for a YouTube download there.
- YouTube sign-in with a real account. The code request against Google
  works; approving it, the token refresh and the signed-in pages have
  only met `tools/fake_youtube.py`. The TV layouts of home and
  subscriptions follow SmartTube's signed-in samples (2025 and February
  2026); the playlist library (`FEplaylist_aggregation`), Watch Later
  (`VLWL`) and history (`FEhistory`) have no signed-in sample at all and
  need a look at what YouTube sends (youtube.md, Sign-in, What still
  needs a real account).
- The Firefox cookies fallback with an age-restricted video and Flathub's
  Firefox on the Frame.
- Casting from the phone's YouTube app. The pairing code and the session
  work against YouTube; a phone linking, its remote's position and play
  or pause, the queue and its reconnecting have only met
  `tools/fake_lounge.py` (youtube.md, Link with TV code, What still needs
  a phone).
- Casting from the Jellyfin apps. A real server (10.11) lists the app as
  remote-controllable while it runs; a phone sending Play, the remote's
  position, tracks, volume and queue, and the keep-alive over hours have
  only met `tools/fake_jellyfin.py`. Check the Jellyfin iPhone app's
  "Play on" list, a film and a two-episode queue from it, pause, seek,
  tracks, volume, next and stop, and that the remote's position follows.
- AirPlay screen mirroring on the Frame with an iPhone (steam-frame-deploy.md,
  Checks that need a person in the headset). The bundled UxPlay starts on
  the headset, passes its GStreamer plugin checks and is announced by the
  app's own mDNS responder (`avahi-browse` there lists it), but its
  pipeline has not played a stream there; on this PC the real UxPlay
  registers on the network and a stand-in phone plays through the relay
  with 40 to 60 ms added, but no phone has mirrored yet. AirPlay stays off
  by default until then.
- Background downloads on the Frame: the systemd unit, a close from Steam
  (does it send a signal?), the charger supply's name in sysfs, and
  whether the sleep lock holds against Steam's own suspend.

## Travel

- Background downloads when Manatee was killed without a signal: a small
  watcher, or a systemd path unit on the store, to start the service
  anyway.
- Download a whole season from a home row card, and "next 5 unwatched" for
  a show.
- Remove an episode once watched and fetch the next one when on Wi-Fi.
- A storage budget ("keep downloads under 60 GB"), oldest watched first.
- Battery level and time left on the player bar, and whether the film ends
  before the battery does.
- A pre-flight page: what is downloaded, that it plays offline, that
  progress is synced.

## Playback

- Skip intro and credits from Jellyfin's media segments.
- Playback speed.
- Sleep timer.
- Scrub previews on the real server (needs trickplay turned on in
  Jellyfin; the code is in place).
- A check of E-AC3 and TrueHD output, and a night mode that evens out loud
  and quiet parts.
- 3D and 180/360 video, beyond what exists (architecture.md, 3D and
  180/360 video): fisheye lenses, MV-HEVC, the spherical metadata in MP4
  and Matroska files (mpv does not pass it on), 3D marked only in the
  H.264 stream, picture subtitles over 180/360, YouTube's 360 videos, and
  3D in overlay mode.
- Show the active audio and subtitle choice on episode and movie pages.
- Casting from the Jellyfin apps, beyond what exists: repeat and shuffle
  modes (`SetRepeatMode`, `SetShuffleQueue`), the phone removing or
  moving queue entries (the server sends no message for that; it would
  mean reading the session's queue back), a now-playing picture for
  songs instead of a dark screen, and playback speed.
- AirPlay, beyond screen mirroring (architecture.md, AirPlay):
  - Video sent from apps (Infuse, Photos: the phone passes a URL and steps
    aside, so it can sleep and the picture is the original file). UxPlay
    takes such URLs only from the YouTube app (`-hls`), plays them in its
    own GStreamer player and keeps the address to itself. Playing them in
    mpv, with seek and pause sent back to the phone, would need a change to
    UxPlay (it is GPL-3, so a patch would ship as its own source) or
    another receiver. YouTube already casts with Link with TV code.
  - Sound only (Manatee as an AirPlay speaker): the sound already reaches
    the relay; a player with a dark screen or the cover art would show it.
  - H.265 and 4K mirroring (`-h265`), once H.264 is checked on the Frame.
  - A PIN for new phones, and a list of allowed ones (`-pin`, `-allow`).

## YouTube

The design and the reasons are in [youtube.md](youtube.md). Phases 1 to
5 exist: yt-dlp and Deno as an updatable part, Paste media URL, the
YouTube tab (also without Jellyfin), search, video and channel pages,
playback, downloads with a size choice, comments (the first page kept
with a download), the offline pages, sign-in with a TV code and the
account's feeds, Firefox cookies for videos that need an account, and
Link with TV code, so the phone's YouTube app can send and control
videos.

- Report playback to the account's history. The TV client's `player`
  answer carries `playbackTracking` (videostats playback and watchtime
  addresses); pinging them with the account's token, as the TV app does,
  would mark videos watched and keep YouTube's resume points. Left out
  for now: it is one more `player` call per video with the account, the
  pings' parameters (cpn, cmt, lact, rt, the watched ranges) are
  undocumented and easy to get wrong, and nothing can check them without
  a real account.
- Like, subscribe and add to Watch Later from the video page (TV client
  `like/like`, `subscription/subscribe`, `browse/edit_playlist`).
- The subscriptions page per channel (each channel tab's own feed).
- Casting: check a whole session with a real phone (youtube.md, What
  still needs a phone); being found on the same network without a code
  (DIAL and SSDP, as the YouTube TV app is); the phone's captions and
  playback speed messages; autoplay of a related video when the phone's
  list ends.
- A daily check for a new yt-dlp while online.
- Channel and playlist downloads ("the last 5 from this channel"), still
  one at a time.
- A channel's playlists, Shorts and Live tabs; public playlists signed
  out; recent searches.
- Subtitles and chapters for YouTube videos (yt-dlp has both).
- Comments: emoji (the bundled fonts have none, so they are left out),
  links and timestamps in comment text that seek the video, and the
  comment count kept with a download for the offline Comments button.
- Remember the channel's subscribers and banner with its downloads, for
  the offline channel page.

## Browsing

- Jellyfin collections and playlists as pages of their own (a film's
  page already shows the rest of its box set).
- A film's whole TMDB collection from Seerr on its page, with Request for
  the films the library lacks.
- A "because you watched" row and a random pick.
- More than one user, with a profile picker.
- Download a single episode from a long press on its card.

## Input

- Drag scrolling with hands (pinch and drag).
- The SteamOS system keyboard, if the runtime ever offers it to OpenXR
  apps.

## Platform

- Use P010 from the decoder when SteamOS offers it, and drop the Q10C
  converter (the code already prefers P010; it has not run).
- Zero-copy 10-bit frames into the GL context.
- VP9 in hardware, once the decoder firmware is stable with it.
- Send FFmpeg patch 0009 (`hevc_mp4toannexb` parameter sets) upstream.

## Environments

- Steam Workshop environments (needs Steamworks and an App ID): each item
  is a folder in the layout `scene/environments.h` reads (panorama.jpg,
  info.json, thumb.jpg), dropped beside the user's own. The Steam build
  then bundles only one or two panoramas, and the picker gets a Browse
  button that opens the Workshop.
- Panoramas as cube maps, converted on load, to remove the pinching at the
  top and bottom of the sphere.
- Depth for panoramas: run a depth model (Depth Anything V2 or similar)
  on each panorama once, offline, ship the depth map beside the image, and
  push the sphere's points out to their distance. Gives parallax with head
  movement at little cost. Works for users' own panoramas if the tool to
  make the depth map ships too.
- glTF scenes: load a `.glb` from the same environment folder (cgltf).
  Baked or unlit textures only, with limits on triangles and texture size
  for the Frame. Sources: Poly Haven models (CC0), Kenney and Quaternius
  (CC0), Sketchfab rooms with baked lighting (CC-BY or CC0; keep the
  credits).
- Gaussian splats of real places, if the Frame can draw enough of them in
  stereo. Check licenses of public captures.

## Development

- Work from a Mac: make `tools/build-aarch64.sh` and `tools/deploy-frame.sh`
  run on macOS with Docker Desktop or OrbStack (native ARM there), and add
  a Linux container for the unit tests and headless screenshots. The app
  itself stays Linux only.

## Maybe

Ideas that may never happen.

### Ports

Linux and Windows PC VR are close; Android headsets need packaging and
lifecycle work. An iPhone port is not planned: the UI is built for a
pointer in VR and would need rewriting for touch, and yt-dlp rules out the
App Store.

### Pocket server

A small box (a Raspberry Pi 5 or similar, on a USB-C battery, with a
microSD card or USB SSD) that holds downloads for the headset and the phone
at once. Stop a film in the headset and finish it on the phone.

- It is a copy of the home Jellyfin server, not a second server. It answers
  a small part of the Jellyfin API with the home server's ID, user and item
  IDs, lists only what it holds, and records progress keyed by home item
  IDs. Back on the home network it sends that progress home, as Manatee's
  offline sync does now. Running a real Jellyfin on it would mean two
  libraries, two sets of IDs and two watch histories to match up.
- It downloads by itself while at home, by the same rules as Manatee's
  downloads (seasons, next unwatched, storage budget), and runs yt-dlp for
  YouTube. Downloaded YouTube videos show as their own library.
- It never transcodes. Clients play files as they are.
- It acts as a travel router: it joins hotel Wi-Fi, so devices on it keep
  internet access.
- Manatee treats it as a second address for the home server and prefers it
  when it can reach it.
- The phone client is Infuse, which plays MKV, HEVC, DTS, TrueHD and image
  subtitles itself. The Jellyfin iPhone app leans on the server to convert
  many files and would fail without transcoding.
- Check first: whether Infuse can treat the box and the home server as one
  server with two addresses, or adds the box as a separate share (progress
  still lands on the right items either way).
- Risks: Wi-Fi speed for high bitrate files (a Pi Zero is too slow),
  progress changed on both sides while apart (newest wins), and a
  forgotten or flat box leaves nothing to play, so the headset should keep
  its own downloads as an option.
