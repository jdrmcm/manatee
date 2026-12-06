# YouTube and media URLs

A YouTube section for personal use: search, channels, video pages, related
videos and, signed in, the home feed, subscriptions, Watch Later,
playlists and history. Videos play online through mpv and yt-dlp, and a
download button keeps them in the same store and on the same volumes as
Jellyfin downloads. Offline, the section shows only what is downloaded.
Later the app can act as a "Link with TV code" target, so the YouTube app
on a phone can send videos to the headset.

Browsing uses YouTube's own internal API (InnerTube, the JSON API the
YouTube web and TV apps call). Streams always come from yt-dlp, which keeps
up with YouTube's changes far faster than the app could.

## Phases

| Phase | What | State |
|---|---|---|
| 1 | yt-dlp and Deno as an updatable part; Paste media URL on the Downloads tab (play or download any address yt-dlp reads, or a media file); this design | built |
| 2 | Search, video and channel pages, related videos, online playback | planned |
| 3 | Download button on video pages, quality choice, YouTube downloads in the download store, offline pages (by channel, by date added, search over downloads) | planned |
| 4 | Sign-in with a TV code; home feed, subscriptions, Watch Later, playlists, history | planned |
| 5 | Link with TV code: the app as a cast target for the phone's YouTube app | planned |

## Pieces

Built in phase 1:

| File | Job |
|---|---|
| `core/process.*` | runs a program from an argument vector (`posix_spawn`, no shell), collects its output line by line, kills its whole process group on cancel or timeout |
| `media/media_url.*` | classifies a typed or pasted address (media file, HLS or DASH playlist, page), finds YouTube video ids, makes item ids for web videos |
| `media/media_tools.*` | finds yt-dlp and Deno, reads their versions, updates them from GitHub with checksum checks; SHA-256 and a one-file zip reader for that |
| `media/ytdlp.*` | yt-dlp command lines, its JSON to an `Item` and stream URLs, progress lines, error messages; `YtdlpSource` resolves addresses and downloads |
| `media/downloads.*` | web rows in the same queue: direct files through the same resumable HTTP transfer as library files, pages through `WebSource` (yt-dlp) |
| `media/library_repository.*` | `lookupUrl`, web playback, web downloads; keeps web ids away from Jellyfin (no reports, no sync) |
| `browse/media_url_screen.cpp` | the Media URL page: address field, keyboard, Paste, Play, Download, yt-dlp and Deno versions, Update yt-dlp |

Planned:

| File | Job |
|---|---|
| `media/innertube.*` | InnerTube requests and JSON mapping (pure functions with tests, like `jellyfin_api`): search, browse (channel, playlist, feeds), next (related), with the WEB client anonymously and the TV client signed in |
| `media/youtube_repository.*` | answers for the YouTube pages, store first then network, like the Jellyfin repository; offline answers from downloads |
| `media/youtube_auth.*` | the TV code sign-in and token refresh (phase 4) |
| `media/lounge.*` | the Lounge cast target (phase 5) |
| `browse/youtube_*.cpp` | YouTube tab, search, video page, channel page, feeds |

## yt-dlp and Deno

yt-dlp is not built into the app. YouTube changes its player every few
weeks and yt-dlp ships fixes within days; a copy frozen into a release
would stop working long before the next release. Both programs are plain
files the app can replace.

Where the app looks, first match wins:

1. `<data>/tools/yt-dlp` and `<data>/tools/deno`, put there by an update
   (`<data>` is `$XDG_DATA_HOME/matinee`, or `<config-dir>/data`).
2. `yt-dlp` and `deno` on `PATH`.

A program counts as found only if `--version` runs and prints a version.
yt-dlp's standalone build is a PyInstaller bundle that unpacks itself on
each start, so the check allows 20 s.

Update (the Update yt-dlp button on the Media URL page):

- yt-dlp: the latest release from `api.github.com/repos/yt-dlp/yt-dlp`,
  file `yt-dlp_linux_aarch64` on the Steam Frame, `yt-dlp_linux` on x86_64.
  Both are standalone builds with Python inside, about 40 MB. The file's
  SHA-256 must match the release's `SHA2-256SUMS`.
- Deno: the latest release from `denoland/deno`, file
  `deno-aarch64-unknown-linux-gnu.zip` (or `x86_64`), about 40 MB packed
  and 96 MB unpacked. The zip must match its `.zip.sha256sum` file and the
  unpacked program must match `deno-<arch>-unknown-linux-gnu.sha256sum`.
- The new file goes to `<name>.new`, must run and print its version, and
  only then replaces the old one with a rename. A failed update leaves the
  old program working.
- An update that finds the same version on disk downloads nothing.

The sums come from the same GitHub release as the programs, so they catch
damaged downloads, not a compromised release. yt-dlp also signs its sums
(`SHA2-256SUMS.sig`, GPG); checking that would need a GPG verifier in the
app and is not done.

yt-dlp needs a JavaScript runtime to answer YouTube's player challenges.
Deno 2.3 or later is the one yt-dlp prefers and the only one it enables by
default ([EJS wiki](https://github.com/yt-dlp/yt-dlp/wiki/EJS)). The
standalone yt-dlp builds carry the challenge scripts (`yt-dlp-ejs`), so
nothing is fetched at run time. Without a usable Deno, other sites still
work and YouTube mostly fails.

Every yt-dlp command starts with:

```
<yt-dlp> --ignore-config --no-warnings --cache-dir <data>/tools/cache --js-runtimes deno:<deno>
```

`--ignore-config` keeps a user's own yt-dlp config out of the app's
commands. The address always comes after `--`, so it can never be read as
an option.

Later: check for a new yt-dlp once a day while online (the release list is
one small request) and update on its own, since a stale yt-dlp is the most
likely reason YouTube stops working. Phase 1 updates only on request.

## Streams, formats and merging

`yt-dlp -J -f <spec>` returns the video's details and the streams the spec
chose. YouTube sends picture and sound as separate streams for everything
above 360p. The spec (`ytdlp::formatSpec`) asks, in order:

1. H.264 picture up to 1080p with AAC sound, both over plain HTTPS;
2. any picture up to 1080p with any sound, over HTTPS;
3. the best single stream up to 1080p (HLS included), then anything.

H.264 comes first because the Steam Frame decodes it in hardware; VP9 and
AV1 decode on the CPU there (see architecture.md, Video). YouTube offers
H.264 only up to 1080p, so 1440p and 4K mean VP9 or AV1 in software. A
quality setting in phase 3 can allow them.

### Playing

mpv opens the picture URL and adds the sound URL as an external audio
track (`audio-files`). The headers yt-dlp gives (its User-Agent) go to both
through `http-header-fields`. mpv's own yt-dlp hook (`ytdl_hook`) is not
used: resolving in the app gives the title and thumbnail for the UI, the
same format choice for playing and downloading, and errors the app can
show.

Stream URLs expire after about six hours. A resolve is kept ten minutes,
so Play after a lookup does not ask YouTube twice. A paused video left for
hours will fail on resume; phase 2 should resolve again when mpv reports
HTTP 403 and reopen at the same position.

### Downloading and merging

A download resolves again (old URLs expire), saves yt-dlp's JSON as
`info.json` in the download's folder, and runs yt-dlp once per stream with
`--load-info-json`, so YouTube is asked once per try. yt-dlp writes
`.part` files and resumes them on the next try. The folder ends up with:

```
media.mp4     picture (or picture and sound)
audio.m4a     sound, when it came separately
info.json     yt-dlp's answer, for debugging and future re-reads
item.json     the app's metadata, as for library downloads
```

The two files are not merged. mpv plays them together exactly as it plays
the two streams online, seeking included, so a merged file would add
nothing inside the app. Merging with yt-dlp would need an `ffmpeg` program
next to it: another 70 to 100 MB part to fetch and update for the Frame,
for a step that only copies packets.

If a single file is ever needed (to copy downloads to another device, or
for subtitles yt-dlp embeds), the app can remux it itself: mpv already
links libavformat, and the aarch64 bundle carries it, so a stream copy of
two inputs into one Matroska file is about 150 lines against
`avformat_open_input`, `av_read_frame` and `av_interleaved_write_frame`, with
no new library. That is the plan rather than an ffmpeg program.

Without ffmpeg, yt-dlp also skips its "fixup" steps (rewriting DASH
`.m4a` headers, joining HLS fragments into a clean container). mpv plays
the unfixed files; the one test video played with sound and seeking.

### Direct files

An address ending in a media extension (`.mp4`, `.mkv`, `.webm`, ...)
plays as it is and downloads through the same HTTP transfer as library
files: a `.part` file, synced every 32 MB, resumed with a range request.
HLS and DASH playlists (`.m3u8`, `.mpd`) play directly in mpv and download
through yt-dlp, which joins HLS fragments without ffmpeg.

## Ids, store and offline

Web videos have ids of their own (`media/media_url.h`):

| Id | What |
|---|---|
| `yt:<video id>` | a YouTube video |
| `web:<extractor>:<id>` | a video on another site yt-dlp reads (`web:vimeo:76979871`) |
| `web:url:<hash>` | a media file or playlist by its address (FNV-1a of the address) |

The repository keeps them away from Jellyfin: no playback reports, no
watched state sent, no sync, no library lookup. Their progress is saved in
`user_state` like any other item but never marked dirty, so the sync pass
never sees them. The offline library (home rows, Movies, Shows) leaves
them out; in phase 1 they show only in the downloads view, where a row
plays the video (there is no video page yet).

Item fields added for them: `webUrl` (the page), `channel` and `channelId`.
Artwork refs use the item id `web` and the image address as the tag; a
download keeps a copy in `offline-art/` (long addresses become a hash in
the file name), and online the address is fetched as it is.

The local store went to schema version 4:

| Change | Why |
|---|---|
| `downloads.source` | empty for Jellyfin, `direct` for a media file address, `ytdlp` for a page |
| `downloads.source_url` | the address to fetch from |
| `audioFile` in the `files` JSON | the separate sound file |

Web downloads go into the store of the library in use (the Jellyfin
server and user), on the same volume and under the same folder prefix, so
the storage bar, Pause all, Remove watched, the card handling and the
queue order cover them with no special cases. Downloads by address use the
network only when it is allowed (`--offline` blocks them) and do not wait
for the Jellyfin server.

Phase 3 adds:

- YouTube downloads from video pages, a quality choice (720p, 1080p,
  best), and the H.264 rule above as the default.
- Offline YouTube pages from the download rows: by channel (from
  `item.channel`), by date added, and search over titles and channels. The
  rows are already in memory (`DownloadManager` loads them all), so no new
  table or index is needed at this size.
- YouTube jobs one at a time with a pause of a few seconds between them,
  to stay well under YouTube's rate limits (see Sign-in, risks).
- InnerTube answers stored in the `entries` table under `yt/...` keys,
  like Jellyfin answers, so pages open at once from the last answer.

Offline behaviour, all phases: with no network, `--offline` or the Offline
tab, the YouTube tab lists only downloaded videos, search covers only
them, and nothing calls InnerTube or yt-dlp.

## Sign-in

### What works today (December 2026)

- **yt-dlp has no OAuth.** In November 2024 YouTube stopped accepting
  OAuth tokens from the web clients yt-dlp used; the maintainers said OAuth
  "was only ever intended by YT to work with TV clients" and removed it
  ([yt-dlp#11462](https://github.com/yt-dlp/yt-dlp/issues/11462),
  [PR #11558](https://github.com/yt-dlp/yt-dlp/pull/11558)). Their answer
  is cookies.
- **TV code sign-in still works for the TV client.** SmartTube signs in
  with `POST https://www.youtube.com/o/oauth2/device/code` and
  `/o/oauth2/token` (device grant), scope `http://gdata.youtube.com
  https://www.googleapis.com/auth/youtube-paid-content`, as the YouTube TV
  app does
  ([MediaServiceCore AuthApi](https://github.com/yuliskov/MediaServiceCore/blob/master/youtubeapi/src/main/java/com/liskovsoft/youtubeapi/auth/V2/AuthApi.java),
  [AuthApiHelper](https://github.com/yuliskov/MediaServiceCore/blob/master/youtubeapi/src/main/java/com/liskovsoft/youtubeapi/auth/V2/AuthApiHelper.java),
  reworked December 2025). The client id and secret are read from the
  YouTube TV page's script (`youtube.com/tv`), as YouTube.js does in
  [OAuth2.ts](https://github.com/LuanRT/YouTube.js/blob/main/src/core/OAuth2.ts).
  Signed-in SmartTube users report problems with single sections in
  November 2026 (History and Playlists not loading,
  [SmartTube#6538](https://github.com/yuliskov/SmartTube/issues/6538);
  description pages after sign-in,
  [#6566](https://github.com/yuliskov/SmartTube/issues/6566)), which shows
  the sign-in itself working and the TV API shifting under it.
- **OAuth tokens do not work with the WEB client.** Since March 2025
  YouTube answers 400 to WEB, MWEB and other clients called with an OAuth
  token; cookies still work
  ([YouTube.js#916](https://github.com/LuanRT/YouTube.js/issues/916)). So
  a TV code sign-in means calling the TV client (`TVHTML5`) for the signed
  in pages, whose answers use TV layouts (tiles, shelves) rather than the
  web ones.
- **Cookies work for yt-dlp and InnerTube WEB.** yt-dlp's wiki
  ([Extractors](https://github.com/yt-dlp/yt-dlp/wiki/Extractors)) says to
  export cookies from a private window that is then closed, because
  YouTube rotates the cookies of open tabs. `--cookies-from-browser
  firefox` reads the Flatpak Firefox profile
  (`~/.var/app/org.mozilla.firefox/...`, in yt-dlp's `cookies.py`), which
  is what SteamOS desktop mode installs. Reading the live profile at each
  run sidesteps rotation, since yt-dlp always gets the browser's current
  cookies.

### Recommendation

1. **TV code sign-in for browsing (phase 4).** The headset shows a
   code and `yt.be/activate`; the user enters it on a phone
   that is signed in to Google and picks the account. The app keeps the
   refresh token in `<config>/youtube.json` (mode 0600, like
   `session.json`) and calls the TV client with it for the home feed,
   subscriptions, Watch Later, playlists, history and the library. This is
   the same flow as Quick Connect for Jellyfin: nothing to type in the
   headset, no browser, no password in the app, and it is the flow the
   YouTube TV app itself uses, so it is the least likely to be shut off.
2. **Streams stay anonymous.** yt-dlp never gets the account: playback and
   downloads run as a guest. The token never leaves the InnerTube calls.
   Most of what a person watches plays without an account.
3. **Cookies as an opt-in for videos that need an account**
   (age-restricted, members-only, private): if the user signed in to
   YouTube once in Firefox in desktop mode, the app can pass
   `--cookies-from-browser firefox` for those videos only, after an
   anonymous try failed with a sign-in error. The same cookies are the
   fallback for feeds if YouTube shuts the TV code path: InnerTube WEB with
   cookie auth (`SAPISIDHASH`), as YouTube.js supports.
4. **Not recommended: cookies sent from a phone or PC over the network.**
   Phones cannot export browser cookies without extra apps, a copied
   cookie file goes stale as soon as the source browser rotates it, and it
   is a second pairing protocol to build. Firefox on the Frame gives the
   same result with no protocol.

### Account risks and how the design limits them

yt-dlp's wiki warns that using an account with yt-dlp risks a temporary
or permanent ban, and gives rough limits: about 300 videos an hour as a
guest and about 2000 signed in, with "This content isn't available, try
again later" as the sign of going over. Accounts get flagged for volume
and patterns that look like scraping, mostly bulk downloading with account
cookies.

- The account is never used for stream extraction by default (point 2).
- Signed-in requests are browse calls at the pace a person browses, from
  the TV client the token belongs to. Answers are stored, so going back to
  a page does not ask again.
- YouTube downloads run one at a time with a few seconds between them
  (phase 3); a whole playlist is not fetched in one burst.
- Cookies, when the user opts in, go only to the one video that needs
  them.
- A "Sign in to confirm you're not a bot" answer counts as "try later",
  not as a reason to retry at once.

## Link with TV code (phase 5)

The phone's YouTube app can "Link with TV code" and then send videos and
control playback. The app plays the screen side of the Lounge protocol:
register a screen id, get a lounge token, ask for a pairing code to show,
then hold a long-poll bind channel (`/api/lounge/bc/bind`, device
`LOUNGE_SCREEN`) and answer `setPlaylist`, `play`, `pause`, `seekTo`,
`setVolume` with `nowPlaying` and `onStateChange`. A paired screen stays
paired across restarts (the screen id and token are saved). References:
[yt-cast-receiver](https://github.com/patrickkfkan/yt-cast-receiver)
implements the screen side in Node.js; [pyytlounge](https://github.com/FabioGNR/pyytlounge)
and [iSponsorBlockTV](https://github.com/dmunozv04/iSponsorBlockTV)
implement the remote side, which shows the same messages from the other
end. Sent videos play through the same path as the YouTube pages.

## Risks

- **YouTube breaks yt-dlp.** It happens every few weeks, usually fixed in
  yt-dlp within days. The answer is updating yt-dlp, which is why it is a
  separate part; the planned daily check makes it automatic.
- **PO tokens.** YouTube is gradually requiring a "proof of origin" token
  for some clients. yt-dlp picks clients that do not need one today
  ([PO Token Guide](https://github.com/yt-dlp/yt-dlp/wiki/PO-Token-Guide)).
  If guests need one everywhere, yt-dlp needs a token provider plugin,
  which runs a browser engine or a JS server: heavy on the headset.
- **InnerTube changes.** The app parses YouTube's own JSON, which changes
  without notice; the TV layouts change too. Mapping lives in pure
  functions with tests on saved answers, so a fix is a parser change. A
  page that fails to parse shows what parsed and logs the rest.
- **TV code sign-in shut off.** Fallback: cookies from Firefox on the
  Frame (point 3 above).
- **Deno size.** 96 MB on the device. QuickJS would be smaller, but yt-dlp
  supports it less well and it is slow on the challenge scripts; Deno stays
  the default.
- **Stream URLs expire** mid-playback after hours of pause (see Playing).
- **Terms of service.** This is a personal-use client of an unofficial
  API. It shows no ads and offers downloads, which YouTube's terms do not
  allow outside YouTube Premium's own offline feature.

## Testing

Unit tests (no network): address classification and YouTube ids, item
ids, version parsing, version comparison, sums files, SHA-256, the zip
reader, finding programs on `PATH`, yt-dlp command lines, its JSON for
split and single streams and playlists, progress lines, error messages,
the subprocess runner (arguments reach the program untouched, line
splitting, timeout, a missing program), the store migration from version
3, web rows and their audio file, web progress never dirty, and a direct
file download with no Jellyfin server.

Scripted runs: `tools`, `tools-update`, `wait-tools`, `play-url`,
`download-url` and `open-media-url` (see testing.md). Checked on x86_64 in
December 2026: update fetched yt-dlp 2026.12.06 and Deno 2.9.8 with their
sums; "Me at the zoo" (19 s) resolved, streamed with separate sound,
downloaded as `media.mp4` and `audio.m4a`, and played from disk, online
and with `--offline`; a direct `.mp4` played and downloaded.
