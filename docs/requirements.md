# Steam Frame media client: features and requirements

## Summary
A native VR media app for the Valve Steam Frame that browses and plays a personal Jellyfin library, integrates Seerr requests, and works fully offline for travel. It should feel like a premium TV streaming app (Apple TV, Seerr), not a file browser with a video window. Existing Frame players work but have weak library browsers, cumbersome controls, and bury basic adjustments in settings menus.

## Goals
- Browsing the library is as pleasant as on Apple TV or Seerr.
- Everything about the screen is adjusted by direct manipulation, never by digging through settings.
- Downloaded media plays with no network and no server, start to finish.
- It is usable on a plane, including when headset tracking is unreliable.
- Jellyfin and Seerr feel like one app, not two.

## Library and browsing
- A home screen with a hero/featured banner and horizontal rows: Continue Watching, Next Up, Recently Added, plus rows per library.
- Poster- and backdrop-driven layout with real artwork, not file lists.
- Movie and show detail pages: backdrop, synopsis, year, runtime, rating, cast, seasons and episodes, watched state, resume point.
- Search across the whole library, with filtering and sorting by genre, year, and watched state.
- Clear watched/unwatched and in-progress indicators everywhere.
- Fast and responsive: no long loads between screens, artwork cached, smooth scrolling.
- Text and posters must be crisp and comfortable to read in the headset at normal viewing distance.

## Unified Jellyfin and Seerr
- One search covering both: items already in the library can be played, items not in the library can be requested from the same result.
- Request status (pending, approved, downloading, available) visible on detail pages and in a requests view.
- Discovery rows from Seerr (trending, popular, upcoming) alongside library rows.
- No switching apps or contexts between "what I have" and "what I want".
- Simple sign-in to both services, ideally without typing long passwords in VR.

## The screen
- Grab a corner to resize, grab the screen to move it, pull it closer or push it away. All with the controllers or hands, directly.
- Turn the screen in its own plane by a handle beyond a corner, in steps, with level easy to find. It never tilts by accident.
- Curved and flat options.
- Recenter with one action.
- The screen remembers its last size and position.
- No adjustment should require opening a settings page.

## Playback
- Plays the original files without server transcoding: MKV and MP4, H.264 and HEVC (including 10-bit), AV1 where the headset supports it.
- 4K playback is smooth, with no dropped frames or audio drift.
- HDR content is displayed correctly for the headset's screen.
- Subtitles: embedded and external, with selectable track, size, and position.
- Multiple audio tracks, selectable during playback.
- 3D video (side by side, top and bottom) and 180 and 360 degree video, found from the file or its name, with a manual choice kept per file.
- Resume from where you left off, chapter support, skip forward/back, scrubbing with preview.
- Next-episode autoplay and an Up Next prompt.
- Minimal player controls that appear on demand and get out of the way.
- Efficient on battery and heat, since flights are long.

## Offline and downloads
- Download movies, single episodes, whole seasons, or whole shows, including subtitle files.
- Choose where downloads go, with microSD supported.
- A download queue with progress, pause, resume, cancel, and storage used/remaining.
- An offline library that looks and behaves like the online one, with artwork and metadata, and no server reachable.
- The app launches straight into the offline library when there is no connection. No hanging on a connection attempt, no error wall.
- Watch progress made offline syncs back to Jellyfin when the connection returns.
- Easy cleanup: remove watched downloads, see what is taking space.

## Travel / plane mode
- A dedicated mode for moving vehicles that keeps the screen stable when positional tracking drifts or fails. The screen must not fly away, drop, or teleport.
- Works seated in a cramped space with small head and arm movements.
- Fully controllable with one controller, or hands, without wide gestures.
- Works with the headset's wireless radios off.
- Quick way to see your surroundings (passthrough) without stopping playback.

## Environments and comfort
- A pure dark void and calm 360 degree panoramas as viewing environments, with passthrough on top; panoramas can be added as folders.
- Ambient lighting that dims when playback starts.
- Adjustable screen brightness.
- Comfortable for multi-hour sessions.

## Input
- Controller ray, thumbstick/d-pad navigation, and hand tracking are all first-class.
- Every screen is fully navigable with thumbstick alone, like a TV remote.
- Consistent back behavior everywhere.

## Platform
- Runs natively on the Steam Frame, standalone, with no PC involved.
- Uses the headset's hardware video decoding.
- Survives sleep and wake without losing playback position.

## Quality bar
- Nothing should feel like a prototype: consistent visual design, animations, and focus states.
- No antipatterns from existing Frame players: no settings-only adjustments, no file-list browsing, no modal dead ends.
- Stable over a full-length film without crashes, stutter, or sync drift.

## Biggest risks
- Smooth hardware-decoded video inside a VR scene on this headset. This should be proven before anything else is built.
- Legible, sharp UI text and artwork in VR.

## Priority order
1. Reliable video playback on a grabbable, resizable screen.
2. Jellyfin browsing and streaming.
3. Downloads and the offline library.
4. Seerr integration.
5. Plane mode, environments, and polish.
