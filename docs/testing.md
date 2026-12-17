# Testing

## Unit tests

```sh
ninja -C build && ./build/manatee_tests
```

They cover screen math (facing, level and roll, a long wobbly drag that
ends facing the viewer exactly, a wide swing round a head away from the
anchor's origin with the screen shown facing the head throughout and
after the release, move, push, resize, the corner handles
outside the picture, turning in 15 degree steps and back to level,
curved hit test, recenter, a reset undone with the anchor back, old
settings with a saved orientation), the focus fade (nothing until the
first focus, a short loss ignored, an eased quarter second out and in,
turned round midway), the pinned follow (still under jitter of half a degree, a few mm and a
breathing sway, with the head tilted; turns in yaw, pitch and both that
end at home with a soft start, no overshoot, no backing up and no step in
speed, the same path at 90 and 45 Hz; a fast turn that never trails by
more than the cap; walking and sitting down; a screen that keeps its spot
in view through looks up, down and aside, wherever the anchor sat and with
the head tilted; a grab that pins anew; looking straight up; position lost;
switching between Follow, Lock and Pinned; recenter, also from inside
the zone), environments (info.json kept to its limits, the
folders in order with a user folder replacing a bundled one and broken
ones left out, panoramas decoded as JPEGs only and only at 2:1, scaled
down when too wide, with mipmaps, and thumbnails), the accent options (text contrast, shades), the settings round
trip, focus navigation (staggered keyboard
rows too), finger scrolling, Jellyfin JSON to
model mapping and library query paths, the repository's store-then-server
answers (with a fake transport, including the server going away), session
file permissions, virtual list scrolling and node reuse, the store
migration from version 1, volume listing from a fake mount table (escaped
names, markers, a card taken out), the Files page's places from a fake mount
table, its folder listing (folders first, by name, hidden entries and
other files left out) and its item ids, its stills (the middle, one eye's
part and shape, the tone curve, software decoders only, the cache key,
nothing made for a sweep, stopped for another file, for none and for a
video, found on disk by the next run, closing with the worker stuck;
broken files, and with the `ffmpeg` program, else skipped, real ones: cut
short, no index, sound only, cover art, wide pixels, turned, 3D, HDR), the move from the old name (folders
moved once with their contents, a new folder winning, an old app still
running, a failed rename; a card's folder and marker; the old unit), the download queue against a fake
transport (a dropped connection resumed with a range, pause and resume,
quitting mid-transfer and resuming on the next start, not enough space),
and the sync rule, local progress surviving a reopen, a playback that died
before its stop (stopped where it was left on the next sync, a played flag
from the server's clock undone, a play elsewhere since left alone, kept
while the server is away), playback reports in order, the subtitle
choice, the audio and subtitle choice (language codes, track ranking,
which choice wins), the page stack (replace, back to a page below), and
for Seerr: JSON mapping (results, movie and show details,
seasons, quota), request states (media status, requests, download
progress, request answers) and the merged search with its duplicates
left out; detail pages (Jellyfin's chapters, studios, tags, provider
ids, HDR types and audio layouts; the picture and sound badges and
languages; box sets and a person's titles with their parts; Seerr's
money, release dates, crew, networks, next episode, ratings, people and
credits; dates, ages, money and the 12 and 24 hour clock); the XR overlay
cards (rays first, a turn arc's small card); and the two addresses (the same-server rule, the Seerr
fingerprint, the keeper moving to and from the local address, store
names that survive an address change). The head stabiliser gets synthetic pose streams (drift while
only inferred, a 0.9 m jump while tracked, a dropout with garbage and
NaNs, return 10 cm away, leaning in plane mode, a slow vehicle turn, a
deliberate glance) and must keep the screen within 3 mm per frame and
15 cm overall; plus tap and hold, the ray filter, the refresh rate choice
and the Up Next lead from chapters. Videos by address: address
classification, item ids, yt-dlp and Deno versions, sums files, SHA-256,
the zip reader, yt-dlp command lines and JSON, progress lines, the
subprocess runner, the store migration to version 4, and a direct file
download with no server. YouTube: InnerTube parsing of trimmed real
answers in `tests/innertube/` (search, a video page, a channel page with
its sorts, continuations, a page of comments, a page of replies, comments
turned off), the older comment shape, request bodies, lengths, view
counts and dates, stream expiry, download sizes from yt-dlp's format
list, a download's total from the chosen formats and one count across
its two files, the total shown while a yt-dlp download runs, yt-dlp
downloads one at a time with the pause between, and the YouTube
repository against a fake InnerTube, online and offline, with comments
kept with a download and read back offline. YouTube signed in: the TV
layouts (`tests/innertube/tv_*.json`: home, subscriptions with their
channels, a playlist and its next part, the playlist library, the older
history grid, the account list), the OAuth bodies and answers, the whole
TV code sign-in against a fake Google (approve, deny, expire, refresh,
a refused token, a revoked grant, sign-out with revoke, the file's mode,
the known client pair when the TV page fails), the account's rows on the
tab and a 401 answered by a refresh, the QR encoder, and the Firefox
cookies fallback's errors and profile folder. Casting from a phone: the
pairing code's format, the bind chunks (recorded shapes in
`tests/lounge/`, fed whole and a byte at a time, a bracket inside a
string, junk before a chunk), the pairing answers, the bodies and bind
queries the screen sends, the state machine (a phone joins, casts a list
of two, pause, seek, volume, play, next, previous, the end of a video,
a setPlaylist for the video already playing, stop, a video played on the
headset, the phone leaving, an emptied list), and the `Lounge` against a
fake server in the test (a pairing code and the file's mode, the token
renewed before its end, the session's messages, the screen's messages in
order with the offset counting up, the last message seen sent back,
a forgotten session, the hidden app closing the session and opening it
again, Forget, casting off, goodbye on exit, the pairing kept over a
restart, nothing sent offline). Casting from the Jellyfin apps: the
socket's messages (Play with every field, nulls, Playstate, a
GeneralCommand, keep-alive, junk), the log line that leaves out the
phone's text, the capabilities body, the device name, the socket address,
the queue (a start index, PlayNext and PlayLast while playing and with
nothing playing, the same item twice, next and previous, the entry found
by its item), Jellyfin stream indexes to mpv tracks and back (embedded and
external, subtitles off, no match), the report fields, and
`JellyfinRemote` against a fake socket and server (capabilities then the
socket with the session's header, the keep-alive answered and sent,
commands passed on and the rest kept back, a dropped socket opened again,
a move to the local address, the hidden app closing the socket and
opening it when shown, casting off, a refused socket, a 401 on the
capabilities, signing out, nothing offline). Background downloads: the
settings and their defaults, the folders and store the service picks,
queued rows counted from a store, charger detection from a fake
`/sys/class/power_supply` (a controller's battery left out), the queue
lock (one holder, a crashed holder's file is no lock), the handover
against a forked holder (stops on SIGTERM; one that ignores it is
killed; another app is left alone), the sleep inhibitor's helper ending
when released, and the unit text. The comments panel's place:
beside a default, small, curved and overhead screen (gap, height, facing the
viewer), the same place in the screen's frame wherever the anchor is,
shrinking near the 45 degree limit, over a screen too wide and near
(inside it, in front of it, within 32 degrees, above the controls), and
the way back under 41 degrees. AirPlay: UxPlay's command line and its
output lines (a device name with brackets of its own, failures), the SDP,
H.264 in RTP (single units, STAP-A with the SPS second, FU-A, an
extension header), where UxPlay is found and the bundle's GStreamer
settings, the session (a mirror opens and closes, a second phone taking
over before the first ends, a lost phone, UxPlay going away, the app
letting go), the notice text, the sound fill (silence at once, the phone's
sound carrying on its numbers, silence after a gap), a child on a
pseudo-terminal (line by line, its exit code, a stop), the relay against
local sockets (nothing before the stream, the kept stream handed over with
one time per picture and numbers in order, renumbered after UxPlay starts
again, silence for the sound, nothing after detach), and the receiver
with a stand-in script (started with the relay's ports, events and
airplay.log, drop, a crash restarted after a second, off, not installed).
Media buttons, on two private `dbus-daemon`s, never the desktop's buses
(skipped where the program is missing): the session bus (the properties,
every button, seeking, what is sent on a change and nothing while playback
just moves on, a title that is not UTF-8, a second copy's name), a stand-in
for BlueZ (started after the app, three adapters of which one refuses, the
properties handed over, buttons, the status back, an adapter plugged in
and out, bluetoothd and the whole bus restarted), no bus, and a bus that
never answers.
Portrait pictures keep a 16:9 screen's height and resize like any other.
3D and 180/360 video: layouts from file names (and the titles that must
stay flat), the order of pick, file mark and name, each eye's part of the
frame for even and odd sizes and both eye orders, the picture's shape, the
pick's place in the store and the migration to version 5, and the way a
180/360 video and its panels turn with the head.
They run in about 11 s (the receiver's restart waits a second) and need no
GPU or network.

The YouTube parts of the tests build only with `MANATEE_YOUTUBE` on.
Check both:

```sh
cmake -S . -B build-steam -G Ninja -DMANATEE_YOUTUBE=OFF
ninja -C build-steam && ./build-steam/manatee_tests
```

Under AddressSanitizer and UndefinedBehaviorSanitizer:

```sh
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
ninja -C build-asan && ./build-asan/manatee_tests
```

## Scripted runs

`--headless` renders offscreen through EGL with no window. `--script` (or
`MANATEE_SCRIPT`) drives input. Always pass `--mute` (mpv `ao=null`) and a
scratch `--config-dir` so runs do not touch real settings.

```sh
./build/manatee --headless --mute --config-dir /tmp/mt --size 1600x900 media/tracks.mkv \
  --script "wait-loaded; point 0.5 0.77; click; wait 1; shot /tmp/mt/paused.png; quit"
```

Commands, separated by `;` or new lines:

| Command | Effect |
|---|---|
| `wait S` | wait S seconds |
| `wait-loaded` | wait until the file is open and has a video size |
| `point X Y` | put the mouse at X, Y (0..1 across the view) |
| `move X Y S` | glide the mouse there over S seconds |
| `down [grab]`, `up [grab]` | press or release select (or grab) |
| `click` | press and release select |
| `wheel N` | wheel notches (push away while grabbing) |
| `stick X Y` | right stick, pushes or pulls while grabbing |
| `key NAME` | up, down, left, right, accept, back, menu, recenter, playpause, tilt (a bumper press) |
| `head YAW PITCH` | turn the virtual head, degrees |
| `shot PATH` | save the next frame as PNG (XR: a flat picture, from the left eye with a wider field, of every layer sent to the compositor; passthrough shows black) |
| `shot-screen PATH` | save what the big screen shows (browser or video) at its own resolution |
| `wait-idle [S]` | wait until nothing loads or moves for 0.3 s (give up after S, default 20) |
| `type TEXT` | type into the focused text field |
| `erase [N]` | delete N characters |
| `open ID` | open an item's page (`offline:movies`, `offline:shows` open the offline grids) |
| `play-item ID` | play an item |
| `download ID` | download an item (movie, episode, season or show) |
| `wait-downloads [S]` | wait until nothing is queued or downloading (give up after S, default 600) |
| `downloads` | print a `DOWNLOAD` line per download: id, state, bytes, rate, error |
| `download-pause`, `download-resume` | pause or resume every download |
| `download-remove ID` | remove one download |
| `open-downloads` | open the downloads view |
| `open-search` | open search |
| `open-requests` | open the Seerr requests view |
| `link-seerr` | open the Link Seerr step |
| `open-server` | open the Server page |
| `open-media-url` | open the Media URL page |
| `open-youtube`, `open-youtube-search` | open the YouTube tab, or its search |
| `open-video ID`, `open-channel ID` | open a YouTube video's page (`yt:` optional) or a channel's (`UC...`, `ytc:` optional); `open yt:ID` works too |
| `open-comments ID` | open a YouTube video's comments (two requests: the video's answer, then the first page; from the video page's Comments button it is one) |
| `download-video ID [HEIGHT]` | download a YouTube video, picture no taller than HEIGHT (default 1080) |
| `youtube` | print a `YOUTUBE` line: online, used before, number of YouTube downloads, signed in to YouTube |
| `youtube-sign-in` | open the YouTube sign-in page (it asks for a code at once) |
| `youtube-sign-out` | sign out of YouTube (revokes the token in the background) |
| `youtube-account` | print a `YTACCOUNT` line: signed in, name, handle, the notice after YouTube signed the account out |
| `open-feed NAME` | open one of the account's feeds as a grid: `home`, `subscriptions`, `wl`, `playlists`, `history` |
| `open-playlist ID` | open a playlist's page (`ytp:` optional; `WL` is Watch Later) |
| `cookies on\|off` | the Firefox cookies fallback for videos that need an account |
| `open-link` | open the Link with TV code page (it asks for a code at once) |
| `cast` | print a `CAST` line: available, allowed, linked, session open, phones, the video, its state as the phone sees it, position, the phone's list and index, volume, error |
| `cast-allow on\|off` | Settings, Casting from phones |
| `cast-forget` | Forget phones |
| `wait-cast STATE [S]` | wait until the state the phone sees is STATE (1 playing, 2 paused, 3 loading, 0 ended, -1 none; give up after S, default 60) |
| `cast-remote NAME [KEY=VALUE ...]` | the fake phone sends a message (needs `MANATEE_LOUNGE_URL` and `tools/fake_lounge.py`): `connect`, `disconnect`, `drop`, or any Lounge message such as `setPlaylist videoId=ID videoIds=A,B currentIndex=0` |
| `jf-cast` | print a `JFCAST` line for casting from the Jellyfin apps: available, allowed, connected, the item playing, its state (playing, paused, loading, none), position, the queue and index, volume, mute, the audio and subtitle streams in Jellyfin's numbers, error |
| `jf-cast-allow on\|off` | Settings, Server, Casting |
| `wait-jf STATE [S]` | wait until the Jellyfin cast is `connected` or `disconnected`, or the player is `playing`, `paused`, `loading` or `none` (give up after S, default 60) |
| `jf-remote TYPE [KEY=VALUE ...]` | the fake phone sends a command through `tools/fake_jellyfin.py` (the session's server): `Play`, `Playstate`, `GeneralCommand` or `drop`, such as `Play ItemIds=A,B StartPositionTicks=200000000` |
| `airplay` | print an `AIRPLAY` line: available, on, UxPlay found, running, the session's phase, whether the player shows the phone, packets from UxPlay and to mpv, the picture's size, the error |
| `airplay-allow on\|off` | Settings, AirPlay |
| `wait-airplay STATE [S]` | wait until AirPlay is `off`, `running`, `stopped`, `ready`, `mirroring` or `viewing` (the player shows the phone; give up after S, default 60) |
| `airplay-remote NAME [KEY=VALUE ...]` | an order for the fake phone (needs `MANATEE_AIRPLAY_FAKE_URL` and `tools/fake_airplay.py` as UxPlay): `mirror` (`name=`, `size=WxH`, `fps=`, `sound=no`), `size size=WxH`, `stop`, `crash` |
| `sign-in` | open the Jellyfin sign-in page over the current one |
| `play-url URL`, `download-url URL` | look an address up (prints a `URL` line: ok, id, title, error), then play or download it |
| `tools` | print a `TOOLS` line: yt-dlp and Deno versions, whether they are the app's own copies, whether Deno is usable, the last message |
| `tools-update`, `tools-refresh` | fetch the latest yt-dlp and Deno; look for them again |
| `wait-tools [S]` | wait until no tools check or update runs (give up after S, default 600) |
| `open-settings` | open Settings |
| `open-welcome` | show the first-run welcome page alone |
| `open-files`, `open-airplay` | open the Files page or the AirPlay page (which turns AirPlay on) |
| `play-file PATH` | play a video file on this machine, as the Files page does |
| `accent ID` | set the accent (`iris`, `glacier`, `lagoon`, `sage`, `honey`, `coral`, `rose`, `orchid`, `silver`) |
| `address` | print an `ADDRESS` line: Jellyfin and Seerr on the local or main address, whether a local one is set |
| `seerr` | print a `SEERR` line: linked, can request |
| `offline on\|off` | downloads only by choice, or back online |
| `sync` | run a progress sync pass now |
| `mode` | print a `MODE` line: online or offline, signed in, can download |
| `tracks` | print a `TRACKS` line: tracks, position, duration |
| `pick audio\|sub ID` | select a track as the player's list does, and remember it for the show or movie (`sub 0`: off) |
| `picker audio\|sub\|layout` | open the player's audio, subtitle or 3D and 180/360 list |
| `layout [ID\|auto]` | pick how the file is packed, as the list does: `flat`, `sbs-half`, `sbs-full`, `tb-half`, `tb-full`, `180`, `180-sbs`, `180-tb`, `360`, `360-sbs`, `360-tb`, with `-swap` for the right eye first; `auto` forgets the pick. Alone, print a `LAYOUT` line: the layout, where it came from (default, name, file, picked), what Auto gives, whether it is all around, the way the video and the panels face, sizes |
| `eye left\|right` | desktop: whose picture the view shows |
| `comments` | press the player's Comments button (a YouTube video playing): focus goes to the button, the panel opens or closes |
| `uptime` | print milliseconds since the process started |
| `perf-start`, `perf-stop` | time frames; stop prints a `PERF` line |
| `seek T`, `pause`, `play` | playback |
| `curve`, `recenter`, `screen-width M` | screen: curved or flat, back in front, width in meters |
| `screen-place X Y Z [ROLL]` | put the screen's center there (anchor space, meters) with ROLL degrees |
| `screen-reset` | the view menu's Reset screen; again within six seconds, Undo |
| `screen` | print a `SCREEN` line: center, width, roll, curved, distance from the head, degrees off the line of sight, whether Undo is offered |
| `mark` | start a measurement |
| `stats` | print a `STATS` line: drops, A/V sync since `mark`, decoder, paused |
| `env ID` | environment by id (`void`, a folder name such as `lakeside`) |
| `passthrough on\|off` | passthrough over the environment |
| `env-dim on\|off` | the environment dims while a film plays |
| `env-picker` | open the environment picker on the quick bar |
| `bright N` | brightness up or down N steps of 10% |
| `night on\|off` | warm tint |
| `plane on\|off`, `follow on\|off` | plane mode, follow or lock |
| `tilt on\|off` | controller ray tilt (the simulated XR controller tilts too, so `point` aims 30 degrees high) |
| `placement follow\|lock\|pinned` | screen placement mode |
| `view` | print a `VIEW` line: environment, lights, brightness, plane mode, placement, tracking, ray tilt, the screen's roll, the corner handle under the pointer (`1:resize`, `1:turn`) |
| `fault drift X Y Z S` | head position slides by X Y Z m over S s, flagged not tracked |
| `fault jump X Y Z` | position jumps at once, still flagged tracked |
| `fault lost S` | position invalid for S s (garbage values) |
| `fault nan S` | NaN position and orientation for S s |
| `fault turn DEG S` | the vehicle turns DEG degrees over S s (reported yaw drifts) |
| `fault snap`, `fault clear` | offset back to zero; all faults off |
| `stabilize off\|on` | pass the runtime's head straight through (to compare) |
| `trace PATH`, `trace-stop` | CSV per frame: raw and stabilised head, offset, screen center in the runtime's eye frame |
| `session focused\|visible\|hidden\|lost` | lifecycle; `lost` tears the app down and starts it again |
| `pointer hand\|mouse` | the mouse acts as a hand (pinch only, dock shows) |
| `pstick X Y` | the pointer's own stick (moves focus; pushes and pulls while grabbing) |
| `jitter DEG` | shake the pointer ray by up to DEG degrees each frame (a shaky hand; 0 stops) |
| `focus` | print a `FOCUS` line: the focused node's frame and, for a key, its label |
| `rss` | print the process's resident memory |
| `quit` | exit |

`MANATEE_WEB_EXPIRE_S=N` makes web video stream addresses count as
expiring N seconds after they were resolved; with N a little over 600 a
paused video is resolved again and reopened after a few seconds.

`MANATEE_OVERLAY_UI=1` makes the desktop and headless modes show the
overlay mode's controls (Background dim on the quick bar, the dock on
every page, Quit), so a screenshot can check them without SteamVR. No dim
is drawn.

With `--headless` there is no clipboard; `MANATEE_CLIPBOARD=TEXT` stands in
for it, so the Media URL page opens with that address filled in.

In XR mode scripts also drive a simulated right controller: `point`,
`move`, `down`, `up`, `click`, `stick`, `pstick` and `jitter` take over
the right hand after the OpenXR action read, so everything after it is the
real input path. The controller is held low and right, 2.2 m in front of the screen, and
aims at the point on the screen given in 0..1 across and down (`point
0.5 0.5` is the screen's center). `fault` changes the head's flags the
same way, `session focused` treats the session as focused whatever the
runtime says (so input reaches the app with the headset idle; `session
auto` follows the runtime again), and `shot` with a simulated controller
looks from the left eye toward the screen. Shots work while the headset is
idle; `~/devkit-utils/deckard-capture` only shows a picture while the
compositor renders (someone wears the headset).

```sh
~/manatee/app/manatee.sh --xr --mute --offline --config-dir ~/manatee/tmp/cfg media/h264-1080p.mp4 \
  --script "wait-loaded; session focused; point 0.6 0.5; fault lost 10; wait 4.5; shot /tmp/badge.png; quit"
``` `--no-passthrough` makes the desktop act as a runtime without
`ALPHA_BLEND`. `MANATEE_NO_SYSTEM_FONTS=1` ignores installed CJK fonts, as
on a headset without them.

## YouTube runs

These talk to YouTube for real; keep them short and few (a search, a
page or two, a short video). yt-dlp and Deno must be in the config dir's
`data/tools` (`tools-update` fetches them once; reuse that config dir).

```sh
./build/manatee --headless --mute --config-dir /tmp/mt-yt --size 1600x900 \
  --script "wait-idle 10; open-youtube-search; type veritasium; wait 1; wait-idle 15; shot-screen /tmp/mt-yt/search.png; \
            open-video jNQXAC9IVRw; wait-idle 15; key accept; wait-loaded; wait 3; tracks; quit"
./build/manatee --headless --mute --config-dir /tmp/mt-yt \
  --script "wait-idle 10; download-video jNQXAC9IVRw 360; wait-downloads 120; downloads; quit"
./build/manatee --headless --mute --offline --config-dir /tmp/mt-yt \
  --script "wait-idle 10; youtube; shot-screen /tmp/mt-yt/offline.png; quit"
```

Comments, from the video page by keys (Play, then right three times to
Comments), the replies of the first comment, then Newest; offline, the
page kept with the download:

```sh
./build/manatee --headless --mute --config-dir /tmp/mt-yt --size 1600x900 \
  --script "wait-idle 10; open-video jNQXAC9IVRw; wait-idle 15; key right; key right; key right; key accept; \
            wait 1; wait-idle 15; shot-screen /tmp/mt-yt/comments.png; key down; key accept; wait 1; wait-idle 15; \
            shot-screen /tmp/mt-yt/replies.png; key back; wait 1; key left; key right; key accept; wait 1; wait-idle 15; \
            shot-screen /tmp/mt-yt/newest.png; quit"
./build/manatee --headless --mute --offline --config-dir /tmp/mt-yt \
  --script "wait-idle 10; open-comments 5THOUSvpCKk; wait 1; wait-idle 10; shot-screen /tmp/mt-yt/saved.png; quit"
```

The comments page loads the next page when its last comment comes near
the view, so a `wait-idle` there ends quickly; scrolling with `key down`
or `wheel` loads more. Each page is one request: keep these runs short.
The log says `youtube: comments, N` per page and `youtube: kept N
comments with the download`.

The comments panel beside a playing video (`shot`, not `shot-screen`,
so the panel shows; the head turns right to bring it into the desktop
view, whose field is narrower than the headset's). Keys move focus in
the panel; the wheel with the mouse on it scrolls (`wheel -4` scrolls
down); Back leaves the replies, then goes to the player, then closes it.
Making the screen wide (`screen-width 4.2`) puts the panel over it:

```sh
./build/manatee --headless --mute --config-dir /tmp/mt-yt --size 1600x900 \
  --script "wait-idle 10; open-video jNQXAC9IVRw; wait-idle 15; key accept; wait-loaded; wait 1; comments; \
            wait 1; wait-idle 8; head -20 0; key down; wait 1; shot /tmp/mt-yt/player-comments.png; pause; \
            key accept; wait 1; wait-idle 10; shot /tmp/mt-yt/player-comments-replies.png; key back; key back; \
            key back; screen-width 4.2; wait 1; comments; wait 1; head -12 0; \
            shot /tmp/mt-yt/player-comments-over.png; quit"
./build/manatee --headless --mute --offline --config-dir /tmp/mt-yt --size 1600x900 \
  --script "wait-idle 10; play-item yt:5THOUSvpCKk; wait-loaded; wait 1; comments; wait 1; head -20 0; \
            shot /tmp/mt-yt/player-comments-offline.png; quit"
```

The log says `comments: open for ID, beside the screen` (or `over`),
`comments: over the screen (N degrees)` when it moves, and `comments:
closed`. Keys act on the next frame, so a `focus` straight after a key
prints the focus from before it: put `wait 0.2` between them. Settings
from a run (the screen's size) stay in the config dir for the next one.

A download's size shows on the Downloads tab as soon as yt-dlp has
resolved; `downloads` prints it (`total=`) while it runs:

```sh
./build/manatee --headless --mute --config-dir /tmp/mt-yt \
  --script "wait-idle 10; open-downloads; download-video 5THOUSvpCKk 1080; wait 6; downloads; \
            shot-screen /tmp/mt-yt/size.png; wait-downloads 120; downloads; quit"
```

### YouTube sign-in

`tools/fake_youtube.py` stands in for Google's sign-in and the TV client:
it serves the TV page and a script with a client pair, answers the code
request, says "pending" for two polls and then approves (`--deny`,
`--expire` and `--revoked` for the other endings), and answers the
signed-in `browse` calls with the fixtures in `tests/innertube/tv_*.json`.
`MANATEE_YOUTUBE_URL` sends every OAuth and InnerTube request of the app
there; pictures still come from YouTube's image hosts.

```sh
python3 tools/fake_youtube.py --port 8098 &
MANATEE_YOUTUBE_URL=http://127.0.0.1:8098 ./build/manatee --headless --mute --config-dir /tmp/mt-ytfake --size 1600x900 \
  --script "wait-idle 10; open-youtube; wait 1; youtube-sign-in; wait 1.5; shot-screen /tmp/mt-ytfake/signin.png; \
            wait 8; youtube-account; wait-idle 15; shot-screen /tmp/mt-ytfake/tab.png; key down; key down; key down; \
            wait-idle 10; shot-screen /tmp/mt-ytfake/rows.png; open-settings; wait 1; key down; key down; key down; \
            key down; key down; key down; key down; wait-idle 8; shot-screen /tmp/mt-ytfake/settings.png; key back; \
            open-feed subscriptions; wait-idle 10; shot-screen /tmp/mt-ytfake/subs.png; key back; \
            open-playlist WL; wait-idle 10; shot-screen /tmp/mt-ytfake/wl.png; quit"
```

The log says `youtube: TV client id from the TV page`, `youtube: sign-in
code ready`, `youtube: signed in`, then one line per feed (`youtube:
home, 4 items`, `youtube: subscriptions, 4 videos, 2 channels`, ...). The
sign-in page closes itself 1.2 s after the approval. The account lives in
the config dir's `youtube.json`; delete it, or run `youtube-sign-out`, to
start again.

Against Google, the sign-in page can only be shown, never approved by a
script. Ask for a code, take the picture before the first poll (5 s),
and cancel; nothing is kept:

```sh
./build/manatee --headless --mute --config-dir /tmp/mt-yt --size 1600x900 \
  --script "wait-idle 10; youtube-sign-in; wait 4; shot-screen /tmp/mt-yt/signin.png; key back; youtube-account; quit"
```

`zbarimg` reads the QR code in the picture back to the address.

With no Jellyfin session and YouTube used before, the app opens on the
YouTube tab. The log names the formats yt-dlp picked and the YouTube
client the streams are for (`yt-dlp: resolved, formats 137+140, client
TVHTML5`), and how long the stream refused before it answered.

### Casting from a phone

`tools/fake_lounge.py` stands in for YouTube's Lounge API and for a phone
in it: it hands out a screen id, a token and a pairing code, opens bind
sessions with the first answer's shape (`c`, `S`, `loungeStatus`), holds
the long poll (ended after `--poll-s`, a noop every `--noop-s`), prints
every message the app sends as a `SCREEN` line, and takes the phone's
messages from `cast-remote`. `MANATEE_LOUNGE_URL` sends only the Lounge
requests there; the videos still come from YouTube through yt-dlp, so the
run plays real (short) videos. `MANATEE_CAST_HIDDEN_S=N` closes the
session after N seconds hidden instead of five minutes.

```sh
python3 tools/fake_lounge.py --port 8099 --poll-s 20 > /tmp/mt-cast/lounge.out &
MANATEE_LOUNGE_URL=http://127.0.0.1:8099 ./build/manatee --headless --mute --config-dir /tmp/mt-yt --size 1600x900 \
  --script "wait 2; open-link; wait 3; shot-screen /tmp/mt-cast/link.png; cast-remote connect; wait 4; cast; \
            cast-remote setPlaylist videoId=jNQXAC9IVRw currentTime=0 currentIndex=0 listId=PLfake \
              videoIds=jNQXAC9IVRw,5THOUSvpCKk; wait-cast 1 90; wait 2; cast; shot /tmp/mt-cast/play.png; \
            cast-remote pause; wait-cast 2 10; cast-remote seekTo newTime=12; wait 1.5; cast; \
            cast-remote play; wait-cast 1 10; wait 9; wait-cast 1 90; cast; shot /tmp/mt-cast/next.png; \
            cast-remote previous; wait 1; wait-cast 1 90; cast-remote next; wait 1; wait-cast 1 90; \
            cast-remote setVolume volume=30 muted=false; wait 1; cast; cast-remote disconnect; wait 3; cast; \
            cast-remote drop; wait 4; cast; quit"
MANATEE_CAST_HIDDEN_S=3 MANATEE_LOUNGE_URL=http://127.0.0.1:8099 ./build/manatee --headless --mute \
  --config-dir /tmp/mt-yt --size 1600x900 \
  --script "wait 2; cast; open-settings; cast-remote connect; cast-remote setVideo videoId=jNQXAC9IVRw currentTime=5; \
            wait-cast 1 90; session hidden; wait 1; cast-remote play; wait 4; cast; session focused; wait 3; cast; \
            key back; key back; cast-allow off; wait 2; cast; cast-allow on; wait 3; cast; quit"
```

The second run starts with the pairing the first left in `lounge.json`,
opens the video from Settings (Back returns there), stays paused while
hidden (the phone's play is ignored), closes the session after 3 s
hidden and opens it again when shown. The log has a `cast:` line for
pairing, connect, disconnect and each message from the phone; the fake's
output has the phone's messages (`PHONE`) and the app's answers
(`SCREEN nowPlaying`, `onStateChange` with `currentTime`, `duration` and
`state`, `onVolumeChanged`, ...).

Against YouTube, a pairing code can be shown and a session opened, but
no phone can join from a script. Keep it to one run:

```sh
./build/manatee --headless --mute --config-dir /tmp/mt-yt --size 1600x900 \
  --script "wait 2; open-link; wait 6; cast; shot-screen /tmp/mt-yt/link.png; wait 8; cast; quit"
```

The log says `cast: new screen made`, `cast: lounge token, good for 14
days`, `cast: pairing code ready`, `cast: connected`, and on quit `cast:
told the phone the screen is going (200)`. A second run with the same
config dir reuses the screen and token: no `new screen` and no token
line.

## AirPlay runs

`tools/fake_airplay.py` stands in for UxPlay and an iPhone mirroring to
it. The app starts it in UxPlay's place (`MANATEE_UXPLAY`) with UxPlay's
arguments; it prints the lines UxPlay 1.73 prints, never registers on the
network, and on `airplay-remote mirror` sends what UxPlay sends with
`-vrtp` and `-artp`: 1080p (or `size=888x1920`, a phone held upright)
H.264 at 60 pictures a second through UxPlay's own sending pipeline, with
no times on the pictures, and a quiet 440 Hz tone as L16. Each picture
carries its number in 16 cells in its top rows, and `FAKE_AIRPLAY_SEND_LOG`
records when each left. The frame log's `D` lines carry the number and the
time each was drawn, so the two give the delay
(the scratch script below). It needs Python with GStreamer (gi, x264enc)
and numpy.

```sh
MANATEE_FRAMELOG=1 FAKE_AIRPLAY_SEND_LOG=/tmp/mt-ap/send.log \
MANATEE_UXPLAY=$PWD/tools/fake_airplay.py MANATEE_AIRPLAY_FAKE_URL=http://127.0.0.1:8098 \
  ./build/manatee --headless --mute --mpv ao-null-buffer=0.05 --config-dir /tmp/mt-ap --size 1600x900 \
  --script "wait 1; airplay-allow on; wait-airplay ready 10; shot /tmp/mt-ap/before.png; airplay-remote mirror; \
            wait-airplay viewing 15; wait 1; shot /tmp/mt-ap/notice.png; wait 5; shot /tmp/mt-ap/view.png; \
            key menu; wait 1; shot /tmp/mt-ap/controls.png; key back; airplay-remote size size=888x1920; wait 3; \
            airplay; shot /tmp/mt-ap/portrait.png; airplay-remote stop; wait-airplay ready 10; wait 1; airplay; \
            shot /tmp/mt-ap/after.png; quit"
```

```python
# delay per picture: send.log against frames.log
send = {int(n): float(t) for n, t in (l.split() for l in open("/tmp/mt-ap/send.log"))}
first = {}
for l in open("/tmp/mt-ap/logs/frames.log"):
    if l.startswith("D "):
        kv = dict(p.partition("=")[::2] for p in l.split()[2:])
        c = int(kv["code"])
        if c in send and c not in first:
            first[c] = float(kv["ms"]) - send[c]
print(sorted(first.items())[::40])
```

`after.png` matches `before.png` (the page comes back) and the others
differ from each other. `portrait.png` shows a narrow upright screen as
tall as the wide one. `--mpv ao-null-buffer=0.05` gives the null sound
output a 50 ms buffer like a sound card's; its default of 200 ms adds that
much, since the picture follows the sound clock. Results on the
development PC (RTX 4070 Ti, nvdec, headless at 60 Hz):

| | Delay, settled | First seconds |
|---|---|---|
| with sound | 60 ms | 65 to 76 ms |
| `sound=no` (the relay fills silence) | 71 ms | 80 to 92 ms |
| no sound track (`--mpv aid=no`) | 40 ms | |
| before the relay restamped pictures | 4.5 s, A/V desync warnings | |

The first seconds are higher because pictures queue while the decoder
starts; at 60 Hz they drain only when the notice stops animating and the
loop waits on mpv instead of the display (architecture.md, AirPlay).
`wait 8` after `viewing` is enough to see both.

`airplay-remote crash` makes the fake exit: the log says `UxPlay exited
(status 1), again in 1 s`, the player closes and the fake comes back.
After `quit`, `pgrep -f fake_airplay` finds nothing.

With the real UxPlay (built anywhere, for example from its release with
`-DNO_X11_DEPS=ON`), `MANATEE_UXPLAY=/path/to/uxplay` and AirPlay on,
`avahi-browse -rt _airplay._tcp` lists `manatee` while the app runs and
not after it quits, nor after `kill -9` of the app (UxPlay gets SIGTERM
and unregisters). That puts `manatee` on the local network for the
length of the run. No phone can mirror from a script.

## Media button runs

Give the app buses of its own, so the run touches neither the desktop's
media keys nor Bluetooth. `--headless` leaves the buttons off unless
`MANATEE_MEDIA_KEYS=1`.

```sh
mkdir -p /tmp/mt-bus
cat > /tmp/mt-bus/bus.conf <<'EOF'
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><listen>unix:path=/tmp/mt-bus/bus</listen><auth>EXTERNAL</auth>
<policy context="default"><allow send_destination="*"/><allow own="*"/></policy></busconfig>
EOF
dbus-daemon --nofork --config-file=/tmp/mt-bus/bus.conf &
export DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/mt-bus/bus DBUS_SYSTEM_BUS_ADDRESS=unix:path=/tmp/mt-bus/none
MANATEE_MEDIA_KEYS=1 ./build/manatee --headless --mute --config-dir /tmp/mt media/tracks.mkv --script "wait 20; quit" &
playerctl status; playerctl metadata; playerctl play-pause; playerctl position 20; playerctl stop; playerctl status
```

Each button is a `media keys:` line in the log. The last status is Paused,
as Stop pauses. `playerctl` refuses what the app says it cannot do (`next`
with no next episode).

On the headset, not yet done: connect headphones, play a video and look
for `media keys: BlueZ on /org/bluez/hci0 sends headphone buttons here`,
then `media keys: Pause (headphones)` on a press. No such line on a press
means another program's player is in front, or the headphones send none.

## Pointer runs

Drag scrolling, hover and the stick after the ray (real library, read
only; cards open pages, Play is the only thing that plays):

```sh
./build/manatee --headless --mute --dev-session --config-dir /tmp/mt --size 1600x900 \
  --script "wait-idle 30; point 0.6 0.64; wait 0.3; down; move 0.45 0.645 0.15; wait 0.1; up; \
            wait 1.5; shot /tmp/mt/fling.png; point 0.55 0.64; wait 0.2; key right; wait 0.5; focus; quit"
```

Handles under a shaky hand: `pointer hand; jitter 0.6; point 0.81 0.81`
on a playing file, then shots 0.1 s apart; the hot corner should stay hot
and still.

## Player panels and Reset screen

The controls and the view menu at a small and a huge screen, then a
screen put somewhere odd, reset and the reset undone (any file plays;
`head 0 -22` looks down at the huge screen's controls):

```sh
./build/manatee --headless --mute --config-dir /tmp/mt --size 1920x1080 media/h264-1080p.mp4 \
  --script "env lakeside; wait-loaded; pause; point 0.02 0.5; wait 1; shot /tmp/mt/menu.png;
            screen-width 0.6; wait 1.5; point 0.02 0.3; shot /tmp/mt/menu-small.png;
            screen-width 9; wait 1.5; head 0 -22; point 0.02 0.3; wait 0.5; shot /tmp/mt/menu-large.png; head 0 0;
            screen-width 1.2; screen-place 1.4 1.1 -1.6 30; wait 1.5; screen; screen-reset; wait 0.15;
            shot /tmp/mt/reset-mid.png; wait 1.5; screen; screen-reset; wait 1.5; screen; quit"
```

The three `SCREEN` lines read the odd place (`off=48`), the default
(`center=0.00,0.00,-2.40 width=2.80 roll=0 ... off=0.0 undo=1`) and the
odd place again (`undo=0`). The menu is the same size in all three
shots; on the small screen the controls hang under it.

## 3D and 180/360 runs

`tools/make-test-clips.sh` makes one small clip per layout
(`media/vr-test_*.mkv`, `media/3d-test_*.mkv`, `media/marked-3d.mkv`). The
left eye's picture is red with a lime edge and an L on every label, the
right eye's blue with a magenta edge and an R. `eye` shows each in turn:

```sh
./build/manatee --headless --mute --config-dir /tmp/mt --size 1200x750 media/vr-test_180_LR.mkv \
  --script "wait-loaded; layout; pause; wait 0.5; key menu; wait 1; shot /tmp/mt/left.png;
            eye right; wait 0.3; shot /tmp/mt/right.png; head -88 0; wait 0.5; shot /tmp/mt/edge.png; quit"
```

`LAYOUT` reads `180-sbs from=name ... sphere=1`. The first shot is all
red, the second all blue, and the third has the magenta edge, then black.
Look for the other eye's colours at the edges, at the back of a 360 clip
(`head 180 0`) and straight up and down (`head 0 85`). With
`MANATEE_OVERLAY_UI=1` the same clip shows flat, the red picture only.

When the script picks a subtitle, give mpv a moment after `wait-loaded`
(`wait 0.3`), as the track list may come after the size.

## Files page stills

The page lists `Videos` in `$HOME`, so give it a home of its own:

```sh
mkdir -p /tmp/mt-home/Videos
ln -s "$PWD"/media/*.mkv "$PWD"/media/*.mp4 /tmp/mt-home/Videos/
HOME=/tmp/mt-home ./build/manatee --headless --mute --offline --verbose --config-dir /tmp/mt --size 1600x900 \
  --script "wait 1; open-files; wait-idle; shot-screen /tmp/mt/first.png; point 0.5 0.4; wait-idle;
            shot-screen /tmp/mt/hover.png; move 0.5 0.8 0.6; wait-idle; quit"
```

`--verbose` logs each still and the time it took: one for the first row,
one for the hover and one where the glide ends, none on the way. Remove
`cache/stills` in the config folder to make them again.

On a desktop PC (Ryzen 7 9800X3D) a still took about 11 ms for 1080p
H.264, 30 to 60 ms for 4K 10-bit HEVC and 55 ms for 7680x3840 HEVC, with
the files already in memory. Not yet measured on the headset.

## Tracking faults

The desktop front end applies `TrackingSim` to its virtual head: the app
gets the faulted pose and flags, and the scene is drawn from where the
runtime would draw it (the last valid pose while position is invalid). A
trace shows where the screen sits in that view:

```sh
./build/manatee --headless --mute --config-dir /tmp/mt --size 1600x900 media/h264-1080p.mp4 \
  --script "wait-loaded; trace /tmp/mt/t.csv; fault drift 0.6 0 -0.3 5; wait 6; fault jump 0 0.4 0.8; \
            wait 1; fault lost 2; wait 3; fault nan 0.5; wait 6; trace-stop; quit"
```

## Library runs

`--dev-session [PATH]` (or `MANATEE_DEV_SESSION=1` or a path) signs in with
a development session file instead of the sign-in screen. The default path
is `$XDG_CONFIG_HOME/manatee/dev-session.json`, with the keys
`jellyfin_url`, `user_id`, `access_token` and `device_id`. It is never
written to. With `seerr_url` and either `seerr_cookie` (the `connect.sid`
value) or `seerr_api_key` it also links Seerr with that session; with
`seerr_url` alone, the address fills the Link Seerr step.

With `--config-dir` the cache goes to `<config-dir>/cache` unless
`--cache-dir` says otherwise, so a fresh config dir is a cold start:

```sh
./build/manatee --headless --mute --dev-session --config-dir /tmp/mt-cold --size 1600x900 \
  --script "wait-idle 30; uptime; shot-screen /tmp/mt-cold/home.png; quit"
```

The log prints `READY home <ms> (cache|server)` when the first rows show.

`tools/fake_jellyfin.py` stands in for a server: it approves Quick Connect
codes after a few polls (to test the signed-in path) and, with `--media` and
`--tiles`, serves one movie with trickplay sheets (to test scrub previews):

```sh
python3 tools/fake_jellyfin.py --port 8097 &
./build/manatee --headless --mute --config-dir /tmp/mt-fake \
  --script "wait 0.5; type http://127.0.0.1:8097; key accept; wait 12; shot-screen /tmp/mt-fake/a.png; quit"
```

With `--library` it serves a small library instead: a movie, a show with
two seasons of two episodes (all playing `--media`), artwork, external
subtitles, a user with subtitle preferences, and user data that playback
and `POST /UserItems/{id}/UserData` change (each change is logged as a
`USERDATA` line). A stop report follows Jellyfin's rule: past 90% of the
runtime the item counts as played, under 5% the resume point goes.
Options for download tests:

| Option | Effect |
|---|---|
| `--big-mb N` | add a movie of N MB of generated bytes |
| `--rate KB` | send streams at most KB kilobytes per second |
| `--drop-after B` | close each stream connection after B bytes |
| `--scratch DIR` | where the generated file goes |
| `--keepalive-s N` | the `ForceKeepAlive` period of the websocket (casting) |

Every stream honours range requests and logs the range it was asked for.

Stream lists come from `ffprobe` of the served file. For the audio and
subtitle choice:

| Option | Effect |
|---|---|
| `--anime` | add an Anime library: one show of three episodes playing a copy of `--media` (needs two audio and two subtitle tracks, as `media/tracks.mkv` has) with English (default), Japanese and Japanese commentary audio, and English signs (forced, default), English full and French subtitles |
| `--seed` | mark episodes watched or started, so Continue Watching and Next Up have episodes |
| `--sub-mode MODE` | the user's subtitle mode (Always by default) |

```sh
python3 tools/fake_jellyfin.py --port 8097 --library --anime --seed --sub-mode Default \
  --media media/tracks.mkv --scratch /tmp/mt-fake &
```

The fake also answers `/Items/{id}/Ancestors` and a library's file sample
for the language pills.

For detail and person pages the library has more: the Lantern Keeper
films as a box set (Embers, `000000000000000000000000000c0002`, carries
a 4K Dolby Vision and Atmos stream list, chapters with pictures, a
trailer, two special features and, with `--seed`, a resume point), four
more films and two more shows to be similar to, and people with photos,
biographies, birth dates and places (one has died). Test Show has a
network, cast, crew, tags and a critic rating; its episodes have guest
stars, crew and chapters within the clip. Posters, backdrops, logos and
chapter pictures for these are drawn with ffmpeg. With the fake Seerr
running too, the same titles get ratings, recommendations, budgets and
release dates, and people their filmography:

```sh
python3 tools/fake_jellyfin.py --port 8097 --library --seed --media media/tracks.mkv &
python3 tools/fake_seerr.py --port 5055 --jellyfin http://127.0.0.1:8097 &
./build/manatee --headless --mute --config-dir /tmp/mt-seerr --size 1600x900 \
  --script "wait-idle 15; open 000000000000000000000000000c0002; wait-idle 10; shot-screen /tmp/mt-seerr/movie.png; \
            key down; key down; key down; key accept; wait-idle 10; shot-screen /tmp/mt-seerr/person.png; quit"
```

The three downs reach the cast row (past trailers and chapters); accept
opens the first person.

Only test against a real server with read-only use in mind: playback runs
report progress and can change an item's played state and resume point.

Codes from a client other than this app (Seerr) wait for `POST
/QuickConnect/Authorize` from a signed-in user, as on a real server.
`--authorize-off` refuses that call and approves such codes after a few
polls instead, as if someone approved them by hand. The library movie and
show carry TMDB and TVDB ids that match the fake Seerr's catalog.

### Casting from the Jellyfin apps

`tools/fake_jellyfin.py` also stands in for the server's side of "Play
on": it logs `POST /Sessions/Capabilities/Full` as a `CAPABILITIES` line,
serves a websocket at `/socket` that sends `ForceKeepAlive`
(`--keepalive-s`, 60 by default) and answers `KeepAlive` (`SOCKET` lines),
logs every playback report as a `REPORT` line (item, position, paused,
volume, mute, audio and subtitle streams, queue, playlist item), and lists
the sessions at `GET /Sessions` as the phone's cast menu reads them. The
phone is `POST /fake/remote`, which `jf-remote` calls; the fake shapes
the message as the server does and sends it to every open socket (`REMOTE`
lines). `MANATEE_CAST_HIDDEN_S=N` closes the socket after N seconds
hidden instead of five minutes.

Sign in once with Quick Connect, then drive a session (`M` is the movie,
`E1`, `E2` the first two episodes):

```sh
python3 tools/fake_jellyfin.py --port 8097 --library --media media/tracks.mkv --scratch /tmp/mt-jf \
  --keepalive-s 6 2> /tmp/mt-jf/fake.err &
./build/manatee --headless --mute --config-dir /tmp/mt-jf/cfg --size 1600x900 \
  --script "wait 0.5; type http://127.0.0.1:8097; key accept; wait 12; jf-cast; quit"
M=0000000000000000000000000000fa4e E1=00000000000000000000000000e00101 E2=00000000000000000000000000e00102
./build/manatee --headless --mute --config-dir /tmp/mt-jf/cfg --size 1600x900 --script "wait 1; wait-jf connected 20;
  jf-remote Play ItemIds=$M,$E1 PlayCommand=PlayNow StartPositionTicks=200000000; wait-jf playing 30; wait 2; jf-cast;
  jf-remote Playstate Command=Pause; wait-jf paused 10; wait 0.8; jf-cast;
  jf-remote Playstate Command=Seek SeekPositionTicks=450000000; wait 1.5; jf-cast;
  jf-remote GeneralCommand Name=SetAudioStreamIndex Index=2; wait 1;
  jf-remote GeneralCommand Name=SetSubtitleStreamIndex Index=4; wait 1; jf-cast; tracks;
  jf-remote GeneralCommand Name=SetVolume Volume=35; wait 0.8;
  jf-remote GeneralCommand Name=DisplayMessage Header=Phone Text=Hello TimeoutMs=4000; wait 0.6; shot /tmp/mt-jf/message.png;
  jf-remote Playstate Command=Unpause; wait-jf playing 10; wait 1;
  jf-remote Play ItemIds=$E2 PlayCommand=PlayLast; wait 1; jf-cast;
  jf-remote Playstate Command=NextTrack; wait 1; wait-jf playing 30; wait 2; jf-cast; shot /tmp/mt-jf/next.png;
  jf-remote Playstate Command=Stop; wait 2; jf-cast; quit"
```

Each command shows in the log as a `jellyfin cast:` line and in the next
`REPORT`: the pause, the seek to 45 s, audio 2 and subtitles 4 (mpv's
second audio and second subtitle track), volume 35, the queue of two then
three, the next entry with `playlistItem1`, and the stop. The stop report
of an entry still names its own playlist item. A second run covers the
rest:

```sh
MANATEE_CAST_HIDDEN_S=3 ./build/manatee --headless --mute --config-dir /tmp/mt-jf/cfg --size 1600x900 \
  --script "wait 1; wait-jf connected 20; open-settings; wait-idle 10; shot-screen /tmp/mt-jf/settings.png;
  jf-remote Play ItemIds=$E2 StartPositionTicks=100000000; wait-jf playing 30; wait 1;
  session hidden; wait 1; jf-remote Playstate Command=Unpause; wait 5; jf-cast; session focused; wait-jf connected 10;
  jf-remote Playstate Command=Stop; wait 1.5; jf-remote drop; wait-jf connected 15;
  jf-cast-allow off; wait 1; jf-cast; jf-cast-allow on; wait-jf connected 10;
  jf-remote GeneralCommand Name=GoHome; wait 1; quit"
```

Play opens from Settings and Stop returns there; hidden, the item stays
paused (the phone's Unpause is ignored), the socket closes after 3 s and
opens again when shown; a dropped socket comes back after 2 s; casting off
closes it. With a download of the item, the log says `local file`. With
`--offline` there is no socket and `JFCAST available=0`.

Against a real server, only the session's place in the cast list can be
checked from a script, with a scratch config: the app sends GETs, the
capabilities and the socket, and nothing plays. While it runs,
`GET /Sessions?controllableByUserId=<user>` lists `manatee (Linux)` with
`SupportsRemoteControl` true:

```sh
./build/manatee --headless --mute --dev-session --config-dir /tmp/mt-real --size 1600x900 \
  --script "wait 2; wait-jf connected 20; wait 110; jf-cast; quit"
```

## Seerr runs

`tools/fake_seerr.py` stands in for Seerr 3.5. It signs in through the
Jellyfin server given with `--jellyfin` (Jellyfin Quick Connect, as Seerr
does) and serves an invented catalog with artwork through
`/imageproxy/tmdb`, search, discovery, movie and show details (with
budgets, release dates, crew, networks and the next episode), ratings,
recommendations, people and their credits, seasons, requests and quota.
The fake Jellyfin's Lantern Keeper films and the four after them (TMDB
930001 to 930007) are in its catalog as available. Requests move on by themselves: pending, approved after
`--approve-after` seconds (6), downloading with progress for
`--download-seconds` (30), then available and linked to the fake
Jellyfin's movie or show. Two titles go wrong on purpose: Copper Sky is
declined, Static fails. Each sign-in, expiry and request is logged as a
`SEERR` line.

| Option | Effect |
|---|---|
| `--movie-quota N` | N movie requests per 7 days |
| `--no-request` | new users may not request |
| `--no-partial` | shows can only be asked for whole |
| `--auto-approve` | new users' requests skip pending |
| `--expire-after S` | sessions end S seconds after sign-in (the app links again quietly) |
| `--import-user` | the fake Jellyfin user has a Seerr account before signing in (for the API key, `fake-seerr-api-key`) |

Seerr's default port is 5055; the link step guesses it for a Jellyfin
address that is an IP address, a bare host name or port 8096. The whole flow, from an
empty config:

```sh
python3 tools/fake_jellyfin.py --port 8097 --library --media media/tracks.mkv &
python3 tools/fake_seerr.py --port 5055 --jellyfin http://127.0.0.1:8097 &
./build/manatee --headless --mute --config-dir /tmp/mt-seerr \
  --script "wait 0.5; type http://127.0.0.1:8097; key accept; wait 10; key accept; wait 3; seerr; \
            open tmdb:movie:910001; wait-idle 5; key accept; wait 1; shot-screen /tmp/mt-seerr/requested.png; quit"
```

The first `key accept` sends the Jellyfin address (the fake approves the
sign-in code by itself); the second presses Link on the Link Seerr step. `open` takes `tmdb:movie:<id>` and
`tmdb:tv:<id>` for titles not in the library. Restarting the fake Seerr
forgets its sessions, so the next run of the app shows the quiet relink in
the log (`seerr: the session expired`, then `seerr: linked again`).

Never run these against a real Seerr or a real Jellyfin you care about:
linking approves a Quick Connect code on the Jellyfin server and requests
are real requests.

## Two addresses

The fakes stand in for a server with a main and a local address:

| Option | Effect |
|---|---|
| `fake_jellyfin.py --server-id ID` | the Id `/System/Info/Public` and sign-in answer with |
| `fake_jellyfin.py --bind ADDR` | listen there (default 127.0.0.1) |
| `fake_jellyfin.py --discovery URL` | answer LAN discovery (UDP 7359) with URL |
| `fake_jellyfin.py --port P --proxy-to URL` | no server: pass connections on to URL, so port P is a second address of the same server; kill it to make that address go away mid-transfer |
| `fake_seerr.py --vapid KEY` | the web push key in the public settings (another value is another install) |

`MANATEE_DISCOVERY_TO=127.0.0.1` sends the discovery question to this host
instead of broadcasting it. A development session file takes
`jellyfin_local_url` and `seerr_local_url`; a `session.json` written by
hand (with `serverId` and `localUrl`) behaves as a real sign-in.

```sh
python3 tools/fake_jellyfin.py --port 8097 --library --media media/tracks.mkv --big-mb 200 --rate 20000 &
python3 tools/fake_jellyfin.py --port 8098 --proxy-to http://127.0.0.1:8097 &   # the local address
```

Measured on the development PC, headless, muted, a movie downloaded (so
the first home answer waits up to 0.4 s for the server check), warm
cache, 3 runs each, main address up:

| Local address | Home on screen | In use |
|---|---|---|
| none | 256 to 263 ms | main |
| up (same server) | 264 to 271 ms | local |
| connection refused | 257 to 284 ms | main |
| blackholed (`netshim`, packets dropped) | 260 to 270 ms | main |
| another server (`--server-id other`) | 254 to 259 ms | main; it got only `/System/Info/Public` |

With the main address refused or blackholed and the local one up, the
app is online on the local address 0.1 s after start. A 200 MB download
from the local address, which was killed at 114.6 MB, went on from the
main address after 1 s with `Range: bytes=114556928-`, and the file
matched the source (md5). A stream from the local address at 1.5 MB/s,
killed at 16 s: mpv's own retries failed, after 3 s of buffering the app
moved to the main address and opened the stream again at 19.9 s, and it
played on (picture held about 7 s, since the slow fake left little in the
cache). For Seerr, a local address of the same install is used, another
install's (`--vapid other-key`) and a refused one are not.

## Frame log

`MANATEE_FRAMELOG=1` writes `frames.log` next to the log (see
architecture.md, Logs). `tools/framecheck.py frames.log` checks it: a
shown picture older than the one before (`back`), an image acquired
without a picture drawn into it or held past the next frame (`stale`), mpv
drawing an older picture (`reverse`), missed display frames (`late`), work
longer than a display frame (`slow`), and how many display frames each
picture stayed (cadence). It exits non-zero on `back`, `stale` or
`reverse`. `media/frames-1080p.mkv` (`tools/make-test-clips.sh`: HEVC
Main10 1080p, 23.976 fps, 5 minutes, a subtitle line every 2 s) carries its
frame number in the top rows, so pictures are told apart exactly.

With the headset idle, SteamVR keeps the session at SYNCHRONIZED and
`shouldRender` false. `MANATEE_XR_RENDER=always` draws and submits as if
it were true, and `session focused` keeps playback going:

```sh
MANATEE_FRAMELOG=1 MANATEE_XR_RENDER=always ~/manatee/app/manatee.sh --xr --mute --offline \
  --config-dir ~/manatee/tmp/fl media/frames-1080p.mkv \
  --script "wait-loaded; session focused; pick sub 1; wait 290; stats; quit"
python3 tools/framecheck.py ~/manatee/tmp/fl/logs/frames.log
```

## Background download runs

The service runs straight from the build. With `--config-dir` the app
starts it as a detached process (systemd only with the default folders),
so scripted runs stay in their scratch folder. Its log is
`<config-dir>/logs/downloads.log`.

```sh
python3 tools/fake_jellyfin.py --port 8097 --library --media media/h264-1080p.mp4 \
  --big-mb 200 --rate 3000 --scratch /tmp/mt-bg/fake &
# sign in once (Quick Connect against the fake), then queue and quit
./build/manatee --headless --mute --config-dir /tmp/mt-bg/cfg \
  --script "wait 0.5; type http://127.0.0.1:8097; key accept; wait 12; quit"
./build/manatee --headless --mute --config-dir /tmp/mt-bg/cfg \
  --script "wait-idle 10; download 0000000000000000000000000000b16f; download-video jNQXAC9IVRw 360; wait 3; quit"
# the log ends with "downloads: background service started"; then
tail -f /tmp/mt-bg/cfg/logs/downloads.log
# starting the app mid-download takes the queue back
./build/manatee --headless --mute --config-dir /tmp/mt-bg/cfg \
  --script "wait 2; downloads; wait-downloads 120; downloads; quit"
cmp /tmp/mt-bg/cfg/data/downloads/*/0000*/media.mkv /tmp/mt-bg/fake/big.bin
```

`./build/manatee --download-service --config-dir DIR` runs it by hand;
SIGTERM stops it as the app does. `MANATEE_POWER_SUPPLY=DIR` replaces
`/sys/class/power_supply` (a folder per supply with `type`, `online`,
`status`, `scope` files); with "Finish on charger" set, `systemd-inhibit
--list` shows Manatee's sleep lock while a fake `Mains` reads `online` 1,
and it goes within 5 s of writing 0. `systemd-run --user --unit=NAME
./build/manatee --download-service --config-dir DIR` runs it under the
user manager without installing a unit.

Results on the development PC against the fake server at 3 MB/s, 200 MB
movie and a 19 s YouTube video:

| Run | Result |
|---|---|
| quit 3 s into both downloads | service resumed the movie with a range at the app's last byte and finished the YouTube video (its picture was done, the sound not); both finished, "2 finished while Manatee was closed" on the Downloads tab |
| app started 18 s into the service | service stopped on SIGTERM, handover 20 to 42 ms, the app resumed with a range and finished; `cmp` against the source matched |
| service killed with SIGKILL while holding the sleep lock | the inhibitor went with it, the next app took the lock at once and resumed from the last synced 32 MB; `cmp` matched |
| setting off | nothing started; `--download-service` by hand logs that it is off and exits |
| default folders (XDG variables pointing at scratch) | unit written, `systemctl --user start` failed (the manager does not read that folder), the detached process took over |
| under `systemd-run --user` | ran as a unit; the app's SIGTERM ended it and the unit went inactive |

## Offline runs

`--offline` keeps the app off the network entirely: the transport refuses
every request and the log ends with `OFFLINE network requests refused: N`.

`tools/netshim.c` simulates a dead network for one run without touching
system settings. Build it, then load it with `LD_PRELOAD`:

```sh
cc -shared -fPIC -O2 -o /tmp/mt/netshim.so tools/netshim.c -ldl
LD_PRELOAD=/tmp/mt/netshim.so NETLOG=/tmp/mt/net.log FAKE_HOST=fakejelly.test FAKE_HOST_MODE=blackhole \
  ./build/manatee --headless --mute --dev-session /tmp/mt/session.json --config-dir /tmp/mt \
  --script "wait-idle 6; uptime; mode; quit"
```

`NETLOG` records every internet socket, connect, sendto and name lookup.
`FAKE_HOST` makes one hostname resolve to the fake server (`local`), to an
address that never answers (`blackhole`), to nothing (`fail`), or hang
(`stall`, `STALL_SECONDS`). A development session pointing at
`http://fakejelly.test:8097` keeps the same local store across all four,
so downloads made with `local` are there for the others. A development
session's store is keyed by its address and user (a signed-in session's by
the `storeKey` saved at sign-in).

A full disk: run the app with a file size limit and the signal ignored,
so writes fail as they would on a full card:

```sh
sh -c "trap '' XFSZ; ulimit -f 40000; exec ./build/manatee ..."
```

A card: `MANATEE_MOUNTS` names a file in `/proc/mounts` format and
`MANATEE_REMOVABLE_PREFIX` a folder whose subfolders count as removable
mounts. A line `/dev/mmcblk0p1 /tmp/mt/mnt/run/media/deck/CARD exfat rw 0 0`
with `MANATEE_REMOVABLE_PREFIX=/tmp/mt/mnt/run/media/` lists a microSD
card; leaving the line out takes the card out.

## Playback measurements

Measured on the development PC (RTX 4070 Ti, NVIDIA 620.70, Hyprland,
desktop window at 1600x900, 60 Hz), `media/hevc10-4k.mkv` (HEVC Main10,
3840x2160, 24 fps, 35 Mbit/s), muted:

```sh
./build/manatee --mute --config-dir /tmp/mt --size 1600x900 media/hevc10-4k.mkv \
  --script "wait-loaded; wait 3; mark; wait 45; stats; pause; wait 14; quit"
```

| | Result |
|---|---|
| Decoder | `nvdec`, zero copy (`cuda` frames, `p010`) |
| Frames dropped by output, 45 s | 0 |
| Frames dropped by decoder | 0 |
| Delayed frames | 0 |
| A/V sync at end / worst sample | 0.1 ms / 0.3 ms |
| CPU while playing (whole process) | 2.3 % of one core |
| CPU while paused | 0.4 % of one core |

One earlier 40 s run with `nvidia-smi` polling the GPU at the same time
dropped 4 frames with a worst A/V sample of 34 ms; a repeat without the
polling dropped none. Headless runs of the same file, the HDR10 clip, the
AV1 clip and a GLES 3.2 context also dropped nothing.

A/V sync is measured against mpv's null audio output, which keeps real
time but is not a sound card.

## Soak

A real stream (direct play, `static=true`, over the internet with TLS) of
a 175 minute film, HEVC Main10 3840 px wide, 23.976 fps, played from the
command line (no progress reports), headless, muted, Theater environment,
for 33 minutes. Every 50 s the controls opened, focus moved and Back closed
them; every 4 minutes a seek forward of 4 minutes; every 8 minutes a 4 s
pause. `stats` and `rss` every 50 s, CPU from `/proc` every 30 s.

| | Result |
|---|---|
| Decoder | `nvdec` throughout |
| Frames dropped (output / decoder / delayed) | 1 / 0 / 0 (the one in the first 5 minutes) |
| A/V sync | 0.1 ms at every sample; worst single sample 17.4 ms (around a seek); total change 0 |
| Memory (RSS) | 1011 MB at start, 1193 MB at the end; flat (+1.6 MB) over the last 6 minutes |
| CPU (one core) | median 3.3 %, 2.8 to 5.1 % |

The RSS grew in steps after seeks, as mpv's demuxer cache filled toward
its 150 MiB ahead and 50 MiB behind; about 0.9 GB of the start figure is
the NVIDIA driver's mappings. That fits a full cache rather than a leak,
but a longer run with a small cache would show it more clearly.

## Comfort and battery measurements

Development PC as above, headless at 1600x900, muted, CPU of the whole
process from `/proc/<pid>/stat` over 30 s after 10 s of settling:

| | CPU (one core) |
|---|---|
| Browser idle, Void | 0.4 % |
| Browser idle, Theater | 0.4 % |
| 4K HEVC 10-bit playing (`nvdec`), Void | 1.8 % |
| same, paused | 0.4 % |

Frames drawn in 20 s with nothing happening (`perf-start`, `wait 20`,
`perf-stop`): 0 on home in Void and in Theater, and 0 on the search screen
once the caret stopped blinking. `wait-idle` on the search screen settles
5.3 s after typing.

Tracking faults (`fault` commands, trace of the screen center in the
runtime's eye frame): drift of 0.6 m over 5 s, a 0.9 m jump, 2 s of invalid
position and 0.5 s of NaNs moved the screen by 0.0 mm in view over 799
frames; the orientation-only fallback came on after 3 s and went off 5 s
after tracking returned. A 90 degree vehicle turn over 30 s in plane mode
brought the screen back three times, each when it was 29 to 30 degrees
off, at most 20 degrees/s, ending 1.7 degrees off center. With `stabilize
off` the same faults move the screen up to 0.88 m in view, 0.89 m in a
single frame.

## XR

`--xr` needs an OpenXR runtime with `XR_MNDX_egl_enable`.

Nothing in this section has changed since phase 1: XR has still not run.
Plane mode, passthrough, session states, the refresh rate and the input
bindings in the XR front end are written against the OpenXR 1.0 spec and
`XR_FB_display_refresh_rate`, compiled for x86_64 and aarch64, and only
their shared logic ran (in the desktop front end and the unit tests). See
`steam-frame-deploy.md` for what to try first on the headset.

Against SteamVR 2.19.6 on the development PC with its null headset driver,
instance creation, system lookup, extension checks and the GL requirements
call (GL 4.3 to 4.6) worked. `xrCreateSession` then failed with
`XR_ERROR_RUNTIME_FAILURE` because the SteamVR compositor could not open a
headset display and exited. Action bindings, swapchains, frame submission
and layers have not run against any runtime yet.

## Library measurements

Development PC as above, headless at 1600x900, muted, a Jellyfin 10.11
server over the internet (TLS), libraries of a few thousand items.

Launch to a usable home (`READY home`: rows on screen), and to everything
settled (artwork in, background refresh done; `wait-idle` then `uptime`,
minus its 0.3 s quiet period):

| | Rows on screen | Settled |
|---|---|---|
| Cold (empty config and cache), 3 runs | 588 to 660 ms | 1.3 to 1.4 s |
| Warm (cached metadata and artwork), 3 runs | 177 to 187 ms | 0.8 s |

With the server unreachable the UI is up at once; a cold start shows "Can't
reach the server" after the 3 s connect timeout, and a warm start shows the
cached home.

With Seerr linked, discovery rows join home after the library rows. Warm
starts, 3 runs each, headless, muted:

| | Library rows (`READY home`) | Discovery rows (`READY discover`) |
|---|---|---|
| fake Jellyfin and fake Seerr, Seerr linked | 271 to 288 ms | 288 to 305 ms |
| same, Seerr not linked | 281 to 288 ms | |
| real Jellyfin (development session) and fake Seerr (API key in a copy of the development file) | 264 to 281 ms | 284 to 301 ms |
| real Jellyfin, Seerr not linked | 273 to 278 ms | |

On the same day the process took 240 to 280 ms from start to the first
script step (EGL, fonts, panels), so the home rows show on the first
frames either way; discovery rows follow about 20 ms later.

Frames while moving focus along a home row (14 steps, 0.15 s apart, about
2.6 s) and down a library grid while its artwork loads cold (10 steps):

| | Frames | Work per frame avg / p99 / max | Frame interval max | Late frames |
|---|---|---|---|---|
| Home row, warm | 156 | 0.60 / 2.09 / 2.28 ms | 18.5 ms | 0 |
| Library grid, cold | 150 | 0.40 / 1.45 / 1.85 ms | 18.3 ms | 0 |

Work is `App::update`, surface drawing and the scene, with `glFinish` so GPU
time counts. Late means an interval over 1.5 frames at 60 Hz.

Streaming, direct play through the static stream (no server transcode), 120
s measured after 5 s of play:

| File | Decoder | Dropped (output / decoder) | A/V sync worst |
|---|---|---|---|
| HEVC Main10 HDR, 3840x1600, 24 fps, TrueHD, 12.9 GB | `nvdec`, `p010` | 0 / 0 | 0.5 ms |

A 25 s run of a 1080p H.264 stream with an external SRT subtitle dropped 2
frames at the output in headless mode (A/V worst 11.7 ms); the subtitle was
added as an external track.

## Download and offline measurements

Development PC as above, headless, muted, scratch config and download
folders on tmpfs.

Real server (Jellyfin 10.11), one episode (226 MB, external SRT) and one
movie (678 MB, external SRT):

| | Result |
|---|---|
| Throughput, each file alone or both at once | 57 to 101 MB/s (the movie: 678 MB in 7.3 s) |
| Pause at 174.7 MB, resume | resumed with `Range`, 503.2 MB more; the file remuxes with no errors |
| Side files | episode 25 KB, movie 47 KB (subtitle, metadata); artwork 2.5 MB for both |

Launch to the offline home (`READY home ... (offline)`), real library:

| Network | Home on screen |
|---|---|
| `--offline` (3 runs) | 196 to 205 ms |
| server address blackholed (packets dropped) | 622 ms (the 0.4 s wait, then the downloads) |

Warm online start (cached home, server reachable), 3 runs each:

| | Home on screen |
|---|---|
| no downloads | 202 to 207 ms |
| downloads present (waits for the server check, 75 to 166 ms) | 288 to 364 ms |

Fake server, same machine:

| Network | Home on screen | Notes |
|---|---|---|
| connection refused | 200 ms | check fails in 1 ms |
| name does not resolve | 210 ms | |
| address blackholed | 611 ms | check times out at 2 s, offline already |
| name lookup hangs | 596 ms | quitting at 0.8 s ends the process 2.3 s after start |
| no session, downloads present | 237 ms | "Sign in" tab, plays |

With `--offline` the only internet socket in the process is an IPv6
datagram socket the system libmpv's libcurl opens at start to probe IPv6
support. It never connects or sends.

Downloads against the fake server: a 256 MB file at 8 MB/s killed with
SIGKILL after 9 s had 62.8 MB in its part file and 32 MB synced; the next
start resumed at `bytes=33554432-` and the result matched the source
(md5). With a connection dropped every 10 MB, a 64 MB file resumed six
times and matched. A full disk (file size limit) failed the download with
"Disk full" and left no part file.

Progress: killed with SIGKILL during offline playback, the last saved
position was 1.0 s old. Offline progress reached the server on the next
online start (`SYNC sent 2`), with the local save times as
`LastPlayedDate`.
