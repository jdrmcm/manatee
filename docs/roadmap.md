# Roadmap

Nothing here is built. The lists are in rough order of use.

## Check first

These exist but have not been proven on real hardware or servers.

- Seerr search, requests and discovery rows against a real Seerr. Sign-in
  has worked once; the rest has only met `tools/fake_seerr.py`.
- Downloads to a real microSD card.
- Battery drain per hour of playback.
- Plane mode on a real trip.

## Travel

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
- 3D and 180/360 video.
- Show the active audio and subtitle choice on episode and movie pages.

## Browsing

- Jellyfin collections and playlists.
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
- A quality setting for the Theater environment.
- Send FFmpeg patch 0009 (`hevc_mp4toannexb` parameter sets) upstream.
- Ports: Linux and Windows PC VR are close; Android headsets need
  packaging and lifecycle work.
