# YouTube and media URLs

A YouTube section for personal use: search, channels, video pages, related
videos and, signed in, the home feed, subscriptions, Watch Later,
playlists and history. Videos play online through mpv and yt-dlp, and a
download button keeps them in the same store and on the same volumes as
Jellyfin downloads. Offline, the section shows only what is downloaded.
The app is also a "Link with TV code" target, so the YouTube app on a
phone can send videos to the headset and control them.

All of it can be left out at build time with `-DMANATEE_YOUTUBE=OFF`,
which the Steam build does (see steam-frame-deploy.md, The Steam build).
Builds from source keep it.

Browsing uses YouTube's own internal API (InnerTube, the JSON API the
YouTube web and TV apps call). Streams always come from yt-dlp, which keeps
up with YouTube's changes far faster than the app could.

## Phases

| Phase | What | State |
|---|---|---|
| 1 | yt-dlp and Deno as an updatable part; Paste media URL on the Downloads tab (play or download any address yt-dlp reads, or a media file); this design | built |
| 2 | YouTube tab (works without Jellyfin), search, video and channel pages, related videos, online playback, streams opened again after they expire | built |
| 3 | Download button on video pages, quality choice, YouTube downloads in the download store, offline pages (by channel, by date added, search over downloads); comments, with the first page kept with a download | built |
| 4 | Sign-in with a TV code; home feed, subscriptions, Watch Later, playlists, history; Firefox cookies for videos that need an account | built (signed-in pages checked against a fake only) |
| 5 | Link with TV code: the app as a cast target for the phone's YouTube app | built (pairing and the session checked against YouTube, a whole cast against a fake only) |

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

Built in phases 2 and 3:

| File | Job |
|---|---|
| `media/innertube.*` | InnerTube request bodies and headers, the WEB client's name and version, and the mapping of its answers (search, `next`, channel `browse`, continuations, comments) to items and comments; pure functions with tests on trimmed answers in `tests/innertube/` |
| `media/youtube_repository.*` | answers for the YouTube pages: store first, then InnerTube; offline, the downloads alone; the played and opened lists behind the YouTube tab; comments, and the first page kept with a download |
| `media/ytdlp.*` | adds the sizes a video can be downloaded at (`qualities`) and the height a download row asks for |
| `media/downloads.*` | yt-dlp downloads one at a time with a pause between; channel pictures kept with the thumbnails |
| `browse/youtube_screen.cpp` | the YouTube tab: hero, Continue watching, Downloaded, Watched, Channels; offline Recently added and a row per channel |
| `browse/youtube_search_screen.cpp` | search with the on-screen keyboard, videos and channels in a grid |
| `browse/youtube_video_screen.cpp` | a video's page: picture, title, channel, views, date, length, description, Play or Resume, Start over, Download with a size choice, Channel, Comments with their count, related videos |
| `browse/youtube_comments.*` | the comment row, the feed that loads comments or replies page by page into a list, and the panel beside the screen while a video plays |
| `browse/youtube_comments_screen.cpp` | a video's comments: Top and Newest, each comment with its author's picture, name, time, likes and text (long text cut, opened in full when picked), replies on a page of the same kind, more as the list scrolls |
| `scene/side_panel.*` | where the comments panel goes: beside the screen, or over its right part when beside is too far to the side |
| `browse/youtube_channel_screen.cpp` | a channel's page: banner, picture, subscribers, description, its videos with Latest, Popular and Oldest |
| `browse/youtube_look.*` | what the YouTube pages share: the row of video cards, the large picture with its fallback |

Built in phase 4:

| File | Job |
|---|---|
| `media/youtube_auth.*` | the TV code sign-in: the TV client pair, the device code, polling, `<config>/youtube.json`, token refresh, revoked grants, Sign out with revoke; the request bodies and answers as pure functions (`oauth::`) |
| `media/innertube.*` | the TV client (`kTvClient`, `tvHeaders`, `tvBrowseBody`, `tvContinuationBody`, `accountsListBody`) and its layouts (`parseTvFeed`, `parseTvSubscriptions`, `parseTvPlaylist`, `parseAccount`) |
| `media/youtube_repository.*` | the account's feeds (`feed`, `subscriptions`, `playlist`, `feedMore`), their rows on the tab, stored under `yt/acct/<key>/` |
| `media/ytdlp.*`, `media/media_tools.*` | the cookies fallback: `needsAccount`, `cookiesArgs`, `MediaTools::setCookiesFallback` |
| `core/qr.*` | a QR encoder (byte mode, level M, versions 1 to 6) for the sign-in address |
| `browse/youtube_signin_screen.cpp` | the sign-in page: the address, the code, its QR code, the wait, New code, Cancel |
| `browse/youtube_feed_screen.cpp` | a feed or a playlist as a four-column grid, more as it scrolls |
| `tools/fake_youtube.py` | a stand-in for Google's sign-in and the TV client, for runs without an account |

Built in phase 5:

| File | Job |
|---|---|
| `media/lounge.*` | the Lounge cast target: the bind chunk parser, the pairing answers, the bodies and queries the screen sends, the state machine (`lounge::Cast`, no network), and `Lounge` (the pairing, `<config>/lounge.json`, the long poll, sending, backoff, the hidden app) |
| `app/app.*` | the glue: the phone's messages to the player (`castMessages`, `castAct`, `castOpen`), the player as the phone sees it (`castView`), the reports (`castTick`), when the session runs (`updateCastWanted`) |
| `browse/youtube_link_screen.cpp` | the Link with TV code page |
| `browse/settings_screen.cpp`, `browse/youtube_screen.cpp` | Settings, YouTube: Phones, Casting, Forget phones; Link phone on the tab |
| `tools/fake_lounge.py` | a stand-in for the Lounge API and a phone in it |

## yt-dlp and Deno

yt-dlp is not built into the app. YouTube changes its player every few
weeks and yt-dlp ships fixes within days; a copy frozen into a release
would stop working long before the next release. Both programs are plain
files the app can replace.

Where the app looks, first match wins:

1. `<data>/tools/yt-dlp` and `<data>/tools/deno`, put there by an update
   (`<data>` is `$XDG_DATA_HOME/manatee`, or `<config-dir>/data`).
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

A page that cannot play because yt-dlp or Deno is missing, or fails in a
way a newer yt-dlp may fix ("yt-dlp failed", YouTube's bot check, "No
stream to play"), shows the reason under its buttons with Get yt-dlp or
Update yt-dlp beside it; the YouTube tab says so above its rows while
either is missing.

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
H.264 only up to 1080p, so 1440p and 4K mean VP9 or AV1 in software; the
download sizes stop at 1080p for that reason.

### Playing

mpv opens the picture URL and adds the sound URL as an external audio
track (`audio-files`). The headers yt-dlp gives (its User-Agent) go to both
through `http-header-fields`. mpv's own yt-dlp hook (`ytdl_hook`) is not
used: resolving in the app gives the title and thumbnail for the UI, the
same format choice for playing and downloading, and errors the app can
show.

Stream URLs expire after about six hours. A resolve is kept ten minutes,
so Play after a lookup (or after the size check of a download) does not
ask YouTube twice.

YouTube answers 403 to a fresh stream address for the first one to three
seconds after yt-dlp got it (seen in December 2026 with the TV client
addresses yt-dlp picks), and mpv does not try again after a 403. After a
resolve the app asks for the first byte of the picture stream every half
second until it answers 2xx, for at most 8 s, and only then hands the
address to mpv. It costs about 3 s before the first picture.

Expiry: the app reads the address's `expire` value (in the query or the
path of googlevideo addresses; six hours when there is none). Ten minutes
before it, a paused video is resolved again and opened at the same
position, still paused; a playing one is resolved again once it fails or
has buffered for 5 s past that time. A failed resolve tries again two
minutes later. `MANATEE_WEB_EXPIRE_S=N` pretends addresses last N
seconds, to test this.

### Downloading and merging

Download on a video page first asks yt-dlp for the video (the same
resolve Play uses, kept for ten minutes), works out from its format list
what `formatSpec(h)` would pick for 1080, 720, 480 and 360, and offers the
heights that differ with their sizes ("1080p, about 9 MB"). The pick is
kept in the row's source as `ytdlp:<height>` (plain `ytdlp` means 1080),
so a download that resumes later asks for the same size; no table changed.
If yt-dlp cannot say, the usual heights are offered without sizes; a
video that is unavailable or needs an account says so instead.

yt-dlp downloads run one at a time, with 5 s between the end of one and
the start of the next (`DownloadManager::ytdlpGap`); library and direct
file downloads keep running two at a time beside them.

A download resolves again (old URLs expire), saves yt-dlp's JSON as
`info.json` in the download's folder, and runs yt-dlp once per stream with
`--load-info-json`, so YouTube is asked once per try. yt-dlp writes
`.part` files and resumes them on the next try. The folder ends up with:

```
media.mp4      picture (or picture and sound)
audio.m4a      sound, when it came separately
info.json      yt-dlp's answer, for debugging and future re-reads
item.json      the app's metadata, as for library downloads
comments.json  the first page of top comments (YouTube), see Comments
comments/      their authors' pictures
```

The size is known from the start. The resolve's JSON gives each chosen
format a `filesize` (or `filesize_approx`; failing both, the bitrate
`tbr` times the length), and their sum becomes the row's total before the
first byte arrives. yt-dlp then reports each file's progress on its own;
the app adds the bytes of the files before it, so the bar runs from 0 to
the total once across picture and sound. With no size at all, the row
shows only what has arrived, never "of 0". A download picked from the
size list has the size offered there as its total while it waits.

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
| `ytc:<channel id>` | a YouTube channel (pages only; never downloaded or played) |
| `web:<extractor>:<id>` | a video on another site yt-dlp reads (`web:vimeo:76979871`) |
| `web:url:<hash>` | a media file or playlist by its address (FNV-1a of the address) |

The repository keeps them away from Jellyfin: no playback reports, no
watched state sent, no sync, no library lookup. Their progress is saved in
`user_state` like any other item but never marked dirty, so the sync pass
never sees them. The offline library (home rows, Movies, Shows) leaves
them out; they show in the downloads view, where a YouTube row opens its video
page (other sites' rows play at once), and on the YouTube tab.

Item fields added for them: `webUrl` (the page), `channel` and `channelId`,
and in phase 2 `channelThumb` (the channel's picture), `views` and
`published` (as YouTube words them: "1.2M views", "3 years ago"; for a
channel, its subscribers and number of videos). Items made from yt-dlp's
JSON fill `views` and `published` from `view_count` and `upload_date`.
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

Phase 3 added:

- Downloads from video pages with a size choice (see Downloading).
- Offline YouTube pages from the download rows: the tab shows Recently
  added (newest first), then a row per channel (from `item.channel`, the
  channel with the newest download first); search matches every word
  against titles and channels; a video page comes from its download, with
  the channel's other downloads as its row; a channel page lists the
  channel's downloads. The rows are already in memory (`DownloadManager`
  loads them all), so no new table or index is needed at this size.
- Pictures for offline use: the card picture, the large picture
  (`maxresdefault`, when YouTube has one) and the channel's picture go to
  `offline-art/` with the download, as library artwork does. The download
  keeps the pictures and channel of the page it came from; yt-dlp has no
  channel picture.

Offline behaviour: YouTube counts as offline with `--offline`, with the
Offline tab on, with no network route, or for 20 s after a request to
YouTube got no answer (then it tries again). The Jellyfin server plays no
part: YouTube works while Jellyfin is out of reach. Offline, the YouTube
tab lists only downloaded videos, search covers only them, and nothing
calls InnerTube or yt-dlp.

## InnerTube

Pages call `https://www.youtube.com/youtubei/v1/<endpoint>?prettyPrint=false`
with a POST of `{"context": {"client": ...}, ...}`, no API key, through the
app's own HTTP stack:

| Page | Endpoint | Body |
|---|---|---|
| search, as you type (0.5 s after the last key) | `search` | `query` |
| video page and related videos | `next` | `videoId` |
| channel page, Videos tab | `browse` | `browseId` (the channel id), `params` `EgZ2aWRlb3PyBgQKAjoA` |
| more results, more related, more videos, another sort | the same endpoint | `continuation` (a token from the last answer) |
| comments, a sort of them, more, a thread's replies | `next` | `continuation` (see Comments) |

The client is WEB, version `2.20261203.03.00`, language `en` and region
`US`, with a desktop Firefox User-Agent, `X-YouTube-Client-Name: 1` and
`X-YouTube-Client-Version`. All of it sits in `innertube::kWebClient`;
when YouTube stops answering an old version, bump it there (the current
one is `INNERTUBE_CLIENT_VERSION` in the source of www.youtube.com). The
first answer carries an anonymous visitor id (`responseContext.visitorData`);
it is stored (`yt/visitor`) and sent with every later request, in the body
and as `X-Goog-Visitor-Id`, as the web site does.

The parser walks each answer for the pieces it knows, wherever they sit:
`videoRenderer` (search), `lockupViewModel` with a video content type
(related videos, channel grids), `compactVideoRenderer` and
`gridVideoRenderer` (older layouts), `channelRenderer` and the channel
card (`officialCardViewModel` with a `pageHeaderViewModel`) for channels,
and `continuationItemRenderer` for the next token. Shorts, playlists,
mixes, ads and menus are skipped. A video page takes its title, views and
date from `videoPrimaryInfoRenderer`, the channel and description from
`videoSecondaryInfoRenderer`; a channel page its name, handle,
subscribers, picture and banner from the `pageHeaderViewModel`, the
description from `channelMetadataRenderer`, and the sorts (Latest,
Popular, Oldest, each with its token) from the chips above the grid.
`next` gives no length: the page keeps the one of the card it was opened
from, or takes it from a download or from yt-dlp after playing.

### Comments

The video page's `next` answer says where the comments start. The
comments panel (`engagementPanelSectionListRenderer` with the panel id
`engagement-panel-comments-section`) has the count ("10M", its
`contextualInfo`), the sort menu (`sortFilterSubMenuRenderer`: Top and
Newest, each with its own continuation token) and the first page's token;
the comments section under the video (`itemSectionRenderer` with
`sectionIdentifier` `comment-item-section`) has a token too, or a
`messageRenderer` ("Comments are turned off.") when there are none to
show. A page of comments is `next` with that token, the same anonymous WEB
client as everything else.

Current answers split each comment in two. The list holds
`commentThreadRenderer`s with a `commentViewModel` that carries only keys
(`commentKey`, `toolbarStateKey`), the pinned text ("Pinned by @name") and
the thread's replies token. The comment itself sits in
`frameworkUpdates.entityBatchUpdate.mutations`: a `commentEntityPayload`
under `commentKey` with the text (line breaks kept), the time, the author
(name, channel id, picture, verified, the video's own channel) and the
toolbar (likes, replies, who hearted it), and an
`engagementToolbarStateEntityPayload` under `toolbarStateKey` whose
`heartState` says whether the creator hearted it. The parser maps the
entities by key and walks the list. Older answers put everything in one
`commentRenderer` (author, text runs, vote count, reply count, pinned
badge, creator heart); that shape reads too. A page of replies is
`next` with a thread's token and holds `commentViewModel`s directly; its
"Show more replies" token sits in a button.

The comments page shows 20 at a time and asks for the next page when the
list comes within about 1400 panel pixels of its end, one request at a
time. Switching sort starts the list again with that sort's token.
Nothing about comments is stored online; each page is one request.

While a YouTube video plays, the Comments button on the player opens the
same comments in a panel beside the screen, and the video keeps playing
(architecture.md, Comments beside the screen). It asks for the video's
first page as `open-comments` does (the video's `next` answer, then the
first page: two requests), then one request per page, sort or thread,
as on the page. Replies open inside the panel. A downloaded video shows
its kept page with the note, offline or when YouTube does not answer.

When a YouTube video finishes downloading, the download thread asks
YouTube for the video's `next` answer and the first page of top comments
(two requests), fetches the authors' pictures (88 px, a few KB each) and
writes `comments.json` (the app's own JSON, at most 20 comments, no
tokens) and `comments/<n>.img` into the download's folder. It goes when
the download goes. A failure here does not fail the download. Offline, or
when YouTube does not answer, the comments page for a downloaded video
shows that saved page with a note saying so; reply counts show without
the replies.

### Stored answers

Answers are stored in the local store under `yt/search/<query>`,
`yt/video/<id>` and `yt/channel/<id>`, as the app's own JSON, so a page
opens at once from the last answer and refreshes behind; continuations
are not stored. The played list (`yt/recent`, 60) and the opened channels
(`yt/channels`, 30) live there too. The account's answers go under
`yt/acct/<key>/` (`feed/home`, `subscriptions`, `feed/wl`,
`feed/playlists`, `feed/history`, `playlist/<id>`), where the key is a
hash of the refresh token, so another sign-in never sees them; Sign out
erases the whole prefix.

Traffic: one request per search (after typing stops), per video page, per
channel page, per page of comments or replies and per scroll past the end
of a list; two more (and the pictures) per downloaded video, for its
comments. Pictures come from
`i.ytimg.com` and `yt3.ggpht.com` through the image cache.

## Without Jellyfin

The YouTube tab needs no Jellyfin session. With none (a fresh install,
signed out, or never signed in), the app opens a local store: the last
library's (for its downloads) or one of its own named `local`. The first
page is home when library downloads exist, the YouTube tab when YouTube
was used here before (something played, opened or downloaded), the
welcome page on the very first run, and home otherwise (see
architecture.md, Screens); the sign-in page has a YouTube button, and the
YouTube tab a Jellyfin button for signing in later. On the first sign-in
the `local` store (with its downloads, played list and stored answers)
moves to the signed-in library's name, so nothing made before is lost;
download folders keep their place on disk, since rows store them in
full. Signing out opens the local store again, so downloads and YouTube
keep working.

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

### How sign-in works (phase 4)

`media/youtube_auth.*`, owned by the app (it outlives the library store,
which changes with Jellyfin sign-ins), and the sign-in page
(`browse/youtube_signin_screen.cpp`), reached from the YouTube tab's Sign
in and from Settings, YouTube, Account.

1. The client pair. The app reads `youtube.com/tv` (Cobalt User-Agent,
   as YouTube.js does), takes the `<script id="base-js" src=...>` named
   there, and finds `clientId:"...",xx:"..."` in it: the TV app's OAuth
   client id and secret. In December 2026 that was
   `861556708454-d6dlm3lh05idd8npek18k6be8ba3oc68`, the same pair yt-dlp
   and SmartTube used before. If the page or the script cannot be read,
   the app uses that known pair (`oauth::kKnownClient`, the only place it
   is written down). The pair is read once per run, for the first code.
2. The code. `POST /o/oauth2/device/code` with the client id, the scope
   `http://gdata.youtube.com https://www.googleapis.com/auth/youtube-paid-content`,
   a random device id and the device model `ytlr::`. Google answers with
   the device code, the user code, how long it lasts (30 minutes) and how
   often to poll (5 s). The page shows the address Google gives (in
   December 2026 `https://www.google.com/device`, not yt.be/activate; both
   lead to the same approval), the code in large type, and a QR code of
   the address (`core/qr.*`). New code asks again; Cancel (or Back) stops.
3. Polling. `POST /o/oauth2/token` with the pair, the device code and the
   grant type `http://oauth.net/grant_type/device/1.0`, at the interval
   Google gave (5 s more after `slow_down`). `authorization_pending`
   waits; `access_denied` says "Sign-in was denied"; `expired_token`, or
   the code's time running out, says "The code expired"; both offer New
   code. A poll with no answer from the network keeps waiting. Approved
   answers carry an access token (an hour) and a refresh token.
4. The account. The app asks InnerTube's TV client for
   `account/accounts_list` with the new token and keeps the selected
   account's name, handle and picture. Everything goes to
   `<config>/youtube.json`, written through a temp file with mode 0600, as
   `session.json` is: the refresh token, the client pair it belongs to,
   the access token and its expiry, the name, handle and picture address.
   The page says "Signed in as NAME" and goes back.
5. Refresh. Before each signed-in call the access token must be good for
   another minute; otherwise `POST /o/oauth2/token` with the refresh
   token and `grant_type=refresh_token`, one refresh at a time. A 401 or
   403 from InnerTube marks the token stale, and the call runs once more
   with a fresh one.
6. Revoked. A refresh answered with `invalid_grant` means the user
   removed the app from the Google account (or the grant expired): the
   file goes, the account rows go, and the tab and Settings say "YouTube
   signed you out. Sign in again to see your feeds." with Sign in beside
   it.
7. Sign out (Settings, two presses) forgets the account at once, deletes
   the file and the stored answers, and sends
   `POST /o/oauth2/revoke?token=<refresh token>` in the background.

`--offline` blocks all of it. `MANATEE_YOUTUBE_URL` points every OAuth
and InnerTube request at another server (`tools/fake_youtube.py`).

### Signed-in pages

The TV client (`innertube::kTvClient`: `TVHTML5`, version
`7.20261202.16.00` from `INNERTUBE_CLIENT_VERSION` on youtube.com/tv,
Cobalt User-Agent, `X-YouTube-Client-Name: 7`, Referer
`https://www.youtube.com/tv`) with `Authorization: Bearer <token>`. The
context adds `tvAppInfo` (`TV_APP_QUALITY_FULL_ANIMATION`, which keeps
Shorts on a shelf of their own) as SmartTube sends it.

| Feed | `browse` id | Layout |
|---|---|---|
| Home | `default` (the TV app's home; `FEwhat_to_watch` answers the same) | `tvSurfaceContentRenderer` with a `sectionListRenderer` of `shelfRenderer`s, each a `horizontalListRenderer` of `tileRenderer`s; an ad (`adSlotRenderer`) and a Shorts shelf among them |
| Subscriptions | `FEsubscriptions` | `tvSecondaryNavRenderer`: an "All" tab with the newest videos (a grid, then shelves), then a tab per channel whose `params` hold the channel id |
| Watch Later | `VLWL` | a playlist page |
| Playlists | `FEplaylist_aggregation` | tiles of `TILE_CONTENT_TYPE_PLAYLIST` (shape not seen signed in) |
| History | `FEhistory` | tiles in shelves or a grid (shape not seen signed in; the 2023 one, a grid of `gridVideoRenderer`, reads too) |
| A playlist | `VL<id>` | `twoColumnRenderer`: `entityMetadataRenderer` (title, `bylines`: channel, "55 videos", views) and a `playlistVideoListRenderer` |
| More of any | `continuation` | `continuationContents` (`sectionListContinuation`, `playlistVideoListContinuation`, `gridContinuation`) |

A tile (`tileRenderer`) has a `contentType`: videos give an item with the
title from `tileMetadataRenderer` (large hero tiles carry it over the
picture), the channel from the first line (its id from a run's browse
endpoint or the long-press menu's "Go to channel"), views ("1B views",
"31 watching", or a bare "26M" in the compact style continuations use)
and age from the other lines, the length or LIVE from
`thumbnailOverlayTimeStatusRenderer`, and YouTube's resume point from
`thumbnailOverlayResumePlaybackRenderer.percentDurationWatched` (shown as
the card's progress and used by Resume until the device has its own).
Playlists become `ytp:<id>` items with the channel and the count;
channels become `ytc:` items. Shorts tiles, ads and menus are left out.
The next part of a page is the section list's, the grid's or the
playlist's `nextContinuationData`, never a single shelf's (that only
scrolls one shelf sideways).

On the tab, signed in and online, the account's rows follow Continue
watching: Home, Subscriptions, Watch Later, Playlists and History, 20
cards each and a See all card that opens the whole list as a grid
(`browse/youtube_feed_screen.cpp`); Channels lists the subscribed
channels first, then channels opened here. The hero picks Continue
watching, else the first of Home ("RECOMMENDED"). The tab answers from
the stored feeds first and asks YouTube again for any feed older than
five minutes (five requests on a first visit, none for five minutes
after). A playlist card opens the playlist's page, also a grid. Offline,
the account's rows hide and the tab is the downloads alone, as before.

Video pages, search, channels, comments and every stream stay anonymous
(WEB client and yt-dlp). The token goes only to the TV client's
`browse` and `account/accounts_list`.

### Cookies for blocked videos

Settings, YouTube, Blocked videos: Off (the default) or Use Firefox
cookies. With it on, a resolve (to play, or before a download) that
failed because the video needs an account (`ytdlp::needsAccount`: the
age check, members only, a private video; not the bot check) runs once
more with `--cookies-from-browser firefox:<profile folder>`. The folder
is Flathub's Firefox (`~/.var/app/org.mozilla.firefox/config/mozilla/firefox`,
or `.mozilla/firefox` there in older builds), as SteamOS desktop mode
installs it; without one, plain `firefox` lets yt-dlp look in its usual
places. A download that needed the cookies passes them to its file steps
too. The first try never has cookies, and nothing else uses them. The note
under the switch says that heavy use can get the Firefox account blocked
(yt-dlp's warning, above).

### Watch history

Not reported. yt-dlp does not do it, and doing it in the app means a TV
client `player` call with the account for each video and pinging the
`playbackTracking` addresses (videostats playback and watchtime) with
undocumented parameters. That is not cheap to get right without a real
account to check against, so it waits (roadmap). History on the tab is
what YouTube already has.

### What still needs a real account

Checked against Google in December 2026: the TV page and its script give
the known client pair; the device code request is accepted and the page
shows Google's code and address (headless, then cancelled; no code was
approved). Checked with anonymous TV client requests: the request shape
(context with `tvAppInfo`) is accepted, a topic page's shelves and tiles,
a public playlist page and its continuation parse, and an invalid bearer
token gets 401.

Not checked, because approving a code needs a real account:

- the token answers and the refresh, the account list's shape (taken from
  SmartTube's model: `accountItem` with `accountName`, `channelHandle`,
  `accountPhoto`), and revoke;
- home and subscriptions as YouTube sends them signed in today: the
  fixtures follow SmartTube's signed-in samples of July 2025 (home) and
  February 2026 (subscriptions), with tiles from anonymous answers;
- Watch Later (`VLWL`), the playlist library (`FEplaylist_aggregation`)
  and history (`FEhistory`): no signed-in sample at all; the parser reads
  any tiles they hold;
- whether Google's QR address could prefill the code (the page encodes
  only the address).

## Link with TV code (phase 5)

The phone's YouTube app can "Link with TV code" and then send videos to
the headset and control them, as it does with a TV. The app plays the
screen side of YouTube's Lounge protocol, the one the YouTube TV app
speaks. Everything goes through YouTube's servers: the phone and the
headset need not be on the same network, and nothing listens on the
headset. References:
[yt-cast-receiver](https://github.com/patrickkfkan/yt-cast-receiver)
(the screen side in Node.js, which this follows),
[pyytlounge](https://github.com/FabioGNR/pyytlounge) and
[iSponsorBlockTV](https://github.com/dmunozv04/iSponsorBlockTV) (the
remote side, the same messages from the other end), and
[kodi-yt-caster](https://github.com/luimu64/kodi-yt-caster) (a screen
whose notes cover what phones did with it).

### Pairing

All on `https://www.youtube.com/api/lounge/pairing/`, no account:

1. `GET generate_screen_id` answers a screen id as plain text. It is made
   once and kept.
2. `POST get_lounge_token_batch` with `screen_ids=<id>` answers
   `{"screens":[{"screenId","loungeToken","expiration",
   "refreshIntervalInMillis"}]}`: a lounge token that lasts 14 days, to
   be renewed after 13 (December 2026). The app asks again when the
   refresh time comes, a day before the end at the latest, or when
   YouTube refuses the token (401, or 400 and 404 on opening a session).
3. `POST get_pairing_code?ctx=pair` with `access_type=permanent`,
   `app=manatee`, `lounge_token`, `screen_id`, `screen_name=Manatee` and
   `device_id` answers 12 digits as plain text. The page shows them in
   groups of three, as the YouTube TV app does (`123 456 789 012`; a
   13th digit would join the last group). A new code comes every five
   minutes while the page is open, and with New code.

The user enters the code in the phone's YouTube app (their picture,
Settings, Watch on TV, Enter TV code). The phone then lists "Manatee"
among its TVs and joins the screen's session; the app takes the first
phone it sees as proof of the link (`linked` in the file). The screen id,
the token with its times, a device id (a UUID of this install) and
`linked` live in `<config>/lounge.json`, mode 0600, so the pairing
survives restarts: the next run binds with the same screen and the phone
finds it. Forget phones deletes the file; the next session makes a new
screen, which no phone knows, so each phone has to link again (the old
entry stays in the phone's list until removed there; it no longer
reaches the app).

A page open with no phone linked yet holds a session too, since the
phone can only join a screen that is bound.

### The session

`/api/lounge/bc/bind`, as device `LOUNGE_SCREEN`. Each request carries
`device`, `id` (the device id), `name`, `app`, `theme=cl`,
`capabilities=dsp,mic,dpa,ntb,que`, `cst=m`, `mdxVersion=2`,
`loungeIdToken`, `VER=8`, `v=2`, a random `zx` and `t=1`; opening and
sending also carry `deviceInfo` (brand Valve, model Steam Frame,
client `TVHTML5`), which phones use to match the screen.

- Open: `POST` with `RID=<n>`, `CVER=1` and the body `count=0`. The answer
  is a chunk of messages: `c` with the session id (`SID`), `S` with the
  gsession id, `loungeStatus` with the devices in the lounge, and a few
  more (`playlistModified`, `onAutoplayModeChanged`,
  `getDiscoveryDeviceId`).
- Poll: `GET` with `RID=rpc`, `SID`, `gsessionid`, `CI=0`, `TYPE=xmlhttp`
  and `AID`, the index of the last message seen. The answer streams: the
  phone's messages as they come, a `noop` now and then, until the server
  ends it, and then the app polls again at once. Nothing for 100 s counts
  as a dead link.
- Send: `POST` with `SID`, `gsessionid`, `RID` (counting up), `AID`, and
  the body `count=N&ofs=<offset>&req0__sc=<name>&req0_<field>=<value>...`;
  the offset counts the screen's messages in the session from 0. Sends go
  out in order on one thread; with no session they are dropped (the
  state goes out again when the next one opens).

Messages come as chunks: a length line, then a JSON array of `[index,
[name, payload]]`, where the payload is an object whose values are all
text (`devices` is JSON inside a string), a list (`c`), a string (`S`),
or nothing (`pause`). The parser does not use the length line: it takes
each top level array by its brackets, minding strings, so a chunk split
anywhere across reads comes out whole, and it skips anything else up to
the end of the line.

Errors: 400 ("Unknown SID") or 410 on a poll or a send means YouTube
forgot the session: a new one opens at once and numbers its messages from
the start. 401 means the token: the next try renews it. No answer or
another status: try again after 2, 4, 8 ... up to 120 s. Three polls in a
row that end within 2 s wait 10 s.

### Messages

From the phone, handled by `lounge::Cast` (pure, tested without a
network) and acted on by the app:

| Message | What happens |
|---|---|
| `loungeStatus` | the phones in the lounge (`REMOTE_CONTROL` devices); a new one gets the whole state |
| `remoteConnected`, `remoteDisconnected` | a phone joins (the whole state goes to it) or leaves; playback goes on |
| `setPlaylist`, `setVideo` | the list (`videoIds`, `currentIndex`, `listId`, `ctt`, `params`) and the video to open at `currentTime`; the same video already playing is not opened again |
| `updatePlaylist` | a new list; the video keeps playing; an empty list stops it |
| `play`, `pause`, `seekTo` (`newTime`) | the player |
| `setVolume` (`volume`, `muted`) | mpv's volume (the headset's own volume is the system's) |
| `next`, `previous` | the next or previous video of the list; previous on the first goes to its start |
| `stopVideo` | closes the player |
| `getNowPlaying`, `getVolume`, `getSubtitlesTrack` | answered |
| `setAutoplayMode`, `getAutoplayMode` | answered `UNSUPPORTED`: the app does not pick related videos by itself |
| `noop`, `c`, `S` | the session's own |

To the phone:

| Message | When | Fields |
|---|---|---|
| `nowPlaying` | a phone joins, a video opens, asked | `videoId`, `currentTime`, `duration`, `state`, `loadedTime`, `seekableStartTime`, `seekableEndTime`, `cpn`, and with the phone's list `listId`, `currentIndex`, `ctt`, `params`; empty with nothing open |
| `onStateChange` | the state changes, a jump of more than 1.5 s (a seek), every 5 s while playing | `state`, `currentTime`, `duration`, `loadedTime`, `seekableStartTime`, `seekableEndTime`, `cpn` |
| `onVolumeChanged` | a phone joins, `setVolume`, asked | `volume`, `muted` |
| `onHasPreviousNextChanged` | a phone joins, the list or the place in it changes | `hasPrevious`, `hasNext` |
| `onAutoplayModeChanged` | a phone joins, asked | `autoplayMode=UNSUPPORTED` |
| `onAdStateChange` | a phone joins, a video opens | `adState=0` (no ad: streams come from yt-dlp) |
| `loungeScreenDisconnected` | the session ends on purpose (quit, casting off, hidden, Forget) | none |

States as the phone reads them: -1 nothing open, 0 ended, 1 playing, 2
paused, 3 loading. Times are seconds as text ("12.345").

### Playback

A video from the phone plays through the same path as the YouTube pages:
the item `yt:<id>` goes to the repository's `playable`, yt-dlp resolves
it (H.264 with separate sound, the 403 wait), or the download plays when
there is one. The player opens from wherever the user is (home, the
YouTube tab, Settings, a video already playing, which closes); Back
returns to that page. Opening takes a few seconds (yt-dlp), and the phone
sees "loading" (3) until the first frame.

The phone's list goes on by itself: when its current video ends, the next
opens. A video started on the headset that is not in the phone's list
replaces the list with that one video, so the phone shows what plays.
When the phone leaves, playback goes on, and so does its list.

### When it runs

Only while Manatee runs: the download service never binds. The session
runs while casting is allowed (Settings, YouTube, Casting: Allow phones,
the default) and a phone has linked, or while the Link with TV code page
is open. Not with `--offline`.

Hidden (headset off or asleep): the app pauses as before. The session
stays open for five minutes, so taking the headset off for a moment keeps
the phone's link; after that the app tells the phone it is going and
closes the session, and opens it again when shown. An idle long poll is
one connection woken by a noop about every 30 s, which costs little, but
over a night it would keep Wi-Fi from sleeping for nothing. While hidden,
a video from the phone opens paused, and `play` is ignored until the
headset is back on. (`MANATEE_CAST_HIDDEN_S` changes the five minutes,
for tests.)

### Settings and pages

Settings, YouTube:

- Phones: "No phone linked", "Linked · ready", "Linked · iPhone
  connected", "Linked · casting off", or the last error; Link with TV
  code opens the page.
- Casting: Off or Allow phones. Linking a phone turns it on.
- Forget phones (two presses).

The YouTube tab has Link phone in its bar while online. The page itself
shows the steps on the phone, the code, and "Waiting for your phone";
when a phone joins it says "Linked with NAME" and goes back.

The log has a `cast:` line for the new screen, the token, the code, each
connect and disconnect with its reason, each message from the phone
(with the video id and time for `setPlaylist`, the time for `seekTo`, the
level for `setVolume`), each phone joining or leaving, and failed sends.
No token, screen id or code goes to the log.

### Found without a code (not built)

The YouTube app also finds TVs on the same network by itself, through
DIAL: the TV answers SSDP searches (`M-SEARCH` for
`urn:dial-multiscreen-org:service:dial:1` on 239.255.255.250:1900) with
the address of a small HTTP server, which describes the device and the
`YouTube` app; the phone POSTs a `pairingCode` to that app, and the TV
registers it (`POST pairing/register_pairing_code` with the screen id),
which pairs it like a typed code. yt-cast-receiver implements this. It
would mean a UDP listener and an HTTP server on the headset, open on
whatever network it joins, so it waits; the typed code needs neither.

### What still needs a phone

Checked against YouTube in December 2026, headless: a screen id, a lounge
token (good for 14 days, renewal after 13) and a pairing code
(`232 934 232 796` on the page); a bind session opened (`c`, `S`,
`loungeStatus`, `getDiscoveryDeviceId` in the first answer) and the long
poll held for 75 s; a second run with the same config bound with the
saved screen and token, asking nothing new; on quit the goodbye answered
200.

Checked only against `tools/fake_lounge.py`: everything after a phone
joins. The fake's messages follow the shapes yt-cast-receiver, pyytlounge
and kodi-yt-caster handle, so these may differ from what a phone sends
today:

- that the phone accepts `app=manatee` and shows "Manatee", and that
  entering the code links it;
- the phone's remote showing the right video, position and play or pause
  from `nowPlaying` and `onStateChange`, and its seek bar following the
  5 s reports;
- `remoteConnected` and `loungeStatus` as the phone sends them, and
  whether it reconnects by itself after the app's session ends and opens
  again (hidden, restart);
- the queue messages (`setPlaylist` with a list, `updatePlaylist`,
  `next`, `previous`) from the phone's queue;
- volume from the phone (it changes mpv's volume only).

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

Unit tests (no network): InnerTube parsing of trimmed real answers
(search with a channel card and a shorts shelf, a video page with related
videos and where its comments start, a video with comments turned off, a
page of comments with its entities, a page of replies, a channel's videos
with its sorts, two continuations), the older comment shape, request
bodies and headers, lengths, view counts and dates, the stored answer
round trip, stream expiry from an address, the download sizes from a
format list, the download's total from the chosen formats (size, rough
size, bitrate) and one count across both files, yt-dlp downloads one at a
time with the pause between, the total shown while a download runs and
no progress for an unknown size, and the YouTube repository against a
fake InnerTube (offline rows by date and channel, offline search, no
request offline, store first then network, the visitor id sent back, the
played and opened rows, comments by token and by video, comments kept
with a download and read back offline with no request), the comments
panel's place (beside a default, small, curved and Bed screen, the same
place in the screen's frame wherever the anchor is, shrinking near the
limit, over a screen too wide and near, the angle limits and the way
back), and emoji left out of comment text. From phase 1:
address classification and YouTube ids, item
ids, version parsing, version comparison, sums files, SHA-256, the zip
reader, finding programs on `PATH`, yt-dlp command lines, its JSON for
split and single streams and playlists, progress lines, error messages,
the subprocess runner (arguments reach the program untouched, line
splitting, timeout, a missing program), the store migration from version
3, web rows and their audio file, web progress never dirty, and a direct
file download with no Jellyfin server.

Phase 4 unit tests (no network): the TV layouts on trimmed answers in
`tests/innertube/tv_*.json` (a topic page and a public playlist with its
continuation, captured anonymously; home and subscriptions laid out as
SmartTube's signed-in samples with tiles from anonymous answers; the
playlist library and the older history grid; the account list), the
subscription tab's channel id, the TV request bodies and headers, the
stored answers' round trip; the OAuth bodies and answers; the whole
sign-in against a fake Google (`FakeGoogle` in tests.cpp: the client pair
from the TV page, two pending polls then approved, the account's name,
`youtube.json` at mode 0600, no refresh while the token is good, a
refresh a minute before the end and after a refused token, a revoked
grant, sign-out with revoke, denied and expired codes, the known pair
when the TV page is down, nothing sent offline); the repository signed
in (the account's rows, five requests then none for five minutes, a feed
page and its next part, Watch Later, a 401 answered by a refresh and the
same call again, sign-out dropping the rows); the QR encoder (finders,
format bits read back, version 6, too long); the cookies fallback's
errors and the Flathub profile.

Phase 5 unit tests (no network): the pairing code's format, the bind
chunks in `tests/lounge/` (the first answer and a phone's session, fed
whole and a byte at a time), the pairing answers, the bodies and queries,
the state machine through a whole cast, and `Lounge` against a fake server
(pairing, the file, token renewal, the session, sends in order, a
forgotten session, hidden, Forget, off, goodbye, a restart, offline).

Scripted runs: `tools`, `tools-update`, `wait-tools`, `play-url`,
`download-url`, `open-media-url`, and for the YouTube pages `open-youtube`,
`open-youtube-search`, `open-video`, `open-channel`, `open-comments`,
`download-video`, `youtube`, `sign-in`, and `comments` for the player's
comments panel; for the account `youtube-sign-in`, `youtube-sign-out`,
`youtube-account`, `open-feed`, `open-playlist` and `cookies`; for
casting `open-link`, `cast`, `cast-allow`, `cast-forget`, `wait-cast` and
`cast-remote` (see testing.md).

Phase 5, checked on x86_64 in December 2026, headless: against YouTube,
the pairing and a session as in "What still needs a phone". Against
`tools/fake_lounge.py`, with real videos through yt-dlp: the page with
its code, a phone joining (the whole state sent, the pairing marked
linked), a list of two ("Me at the zoo", the Veritasium trailer) opened
from the start page, pause, a seek to 12 s while paused, play, the first
video ending and the second opening by itself, previous, next, volume
30, the phone leaving with playback going on, a forgotten session (400)
replaced at once; in a second run, the saved pairing bound at start, a
`setVideo` at 5 s opened from Settings (Back returned there), hidden:
paused, the phone's play ignored, the session closed after 3 s
(`MANATEE_CAST_HIDDEN_S=3`) and opened again when shown with the paused
state sent; casting off and on.

Phase 4, checked on x86_64 in December 2026, headless: against Google, a
device code requested and shown (the TV page gave the known client pair;
Google's address was google.com/device), then cancelled before the first
poll; the QR codes in the screenshots decode to the address. The app's
own TV client bodies, sent anonymously: a topic page (24 tiles and the
next token), a public playlist (15 videos, its title and "55 videos ·
13M views") and its next part, all parsed. Against `tools/fake_youtube.py`:
sign-in through to "Signed in as Test Viewer", the tab with Home,
Subscriptions, Watch Later, Playlists, History and Channels, See all,
the subscriptions grid, Watch Later's page with its next part loading,
Settings with the account and the cookies switch.

Checked on x86_64 in December 2026, headless, against YouTube, with no
Jellyfin session: search ("veritasium": a channel card and 20 videos),
the pages of "Me at the zoo" and "Veritasium Trailer" with related
videos, the Marques Brownlee channel page with its sorts, playing both
(the trailer as 1080p H.264 with separate sound, after the 403 wait), the
trailer paused with `MANATEE_WEB_EXPIRE_S=605` (resolved again and opened
at 3.0 s, still paused, then played on to 6.0 s), downloading both from
their pages (240p, 0.7 MB; 720p, 3.7 MB; one after the other), and then
`--offline`: the tab with Continue watching, Recently added and a row per
channel, search over the downloads, both pages from their downloads, the
channel page from its downloads, and playing from disk, with no request
made. Signing in to the fake Jellyfin afterwards moved the `local` store
over and kept both downloads. Without yt-dlp the tab and the video page
say so and offer Get yt-dlp; an unknown video says "Video unavailable".

Comments, checked on x86_64 in December 2026, headless, against YouTube:
"Me at the zoo" from its page (Comments · 10M), the pinned and hearted
comment first, Newest, the next page while scrolling, a thread's replies
with more replies loading; a video with comments turned off says so. The
Veritasium trailer downloaded at 1080p (two files) kept 20 comments and
their pictures, and with `--offline` its comments page showed them with
the note. The Downloads tab showed "0 MB of 9 MB" as soon as yt-dlp had
resolved and "55 MB of 168 MB" halfway through a 168 MB download.

The comments panel, checked on x86_64 in December 2026, headless: "Me
at the zoo" playing (6.0 s to 7.4 s while the panel opened and loaded),
the panel beside the screen with focus on a comment and the controls
hidden, the wheel loading the next page, Newest and back to Top, a
thread's replies in place with more replies loading, Back out of the
replies, Back to the player, Back closing the panel; the screen made
wider (about 6 m at 2.4 m) and the panel opened again over its right
part, as it was, with no request. The Veritasium trailer downloaded,
with `--offline`: the kept comments and the note, no request, and the
panel open again by itself for the next play.

From phase 1, checked on x86_64 in
December 2026: update fetched yt-dlp 2026.12.06 and Deno 2.9.8 with their
sums; "Me at the zoo" (19 s) resolved, streamed with separate sound,
downloaded as `media.mp4` and `audio.m4a`, and played from disk, online
and with `--offline`; a direct `.mp4` played and downloaded.
