// yt-dlp as a subprocess: resolving a page address to streams for the
// player, and downloading them into the download store.
//
// Resolve runs `yt-dlp -J` with a format choice and reads the JSON: the
// title, channel, length and thumbnail, and one or two stream URLs (YouTube
// sends picture and sound separately above 360p). The player opens the
// picture URL and adds the sound as an external audio track, so nothing has
// to be merged.
//
// A download resolves again (stream URLs expire after a few hours), saves
// the JSON next to the files and runs yt-dlp once per stream with
// --load-info-json, so it never asks YouTube twice for the same thing.
// yt-dlp keeps ".part" files and resumes them. The folder ends up with
// media.<ext> and, for separate sound, audio.<ext>; see docs/youtube.md for
// why they are not merged into one file.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/process.h"
#include "media/downloads.h"
#include "media/media_tools.h"
#include "media/model.h"

namespace mt::media {

// A picture size a video can be downloaded at, with the bytes of the
// streams formatSpec(height) picks for it.
using WebQuality = VideoQuality;

// What yt-dlp says about one video, with the streams it chose.
struct WebVideo {
  Item item;  // id (yt:..., web:...), title, channel, length, thumbnail, page
  std::string videoUrl, audioUrl;  // audioUrl empty: one stream has both
  std::string videoFormat, audioFormat;  // format ids
  std::string videoExt, audioExt;
  std::vector<std::string> headers;  // "Name: value", for both streams
  int64_t size = 0;  // bytes of both streams, 0 when unknown
  bool live = false;
  std::vector<WebQuality> qualities;  // 1080p and down, largest first
};

namespace ytdlp {

// Picture no taller than `maxHeight`, H.264 and AAC first (the Steam
// Frame's decoder takes H.264 and HEVC; AV1 and VP9 fall back to the CPU),
// direct HTTP before HLS, then whatever is best.
std::string formatSpec(int maxHeight);
// `base` is MediaTools::ytdlpCommand().
std::vector<std::string> resolveArgs(const std::vector<std::string>& base, const std::string& url, int maxHeight);
std::vector<std::string> downloadArgs(const std::vector<std::string>& base, const std::string& infoJson,
                                      const std::string& format, const std::string& outPath);
// Reads `yt-dlp -J` output. False if it is not a single video.
bool parseInfo(const std::string& json, WebVideo& out);
// The cap on picture height a download row asks for ("ytdlp:720"), else
// `fallback`.
int rowHeight(const std::string& source, int fallback);
// A progress line from downloadArgs ("MTP <done> <total> <estimate>
// <speed>", NA for unknown).
bool parseProgress(const std::string& line, int64_t& done, int64_t& total, double& rate);
// The size of the whole download during one file's progress: the chosen
// formats' sizes summed (`expected`, 0 when unknown), else the last file's
// own total once it reports one, never less than what arrived (`before`
// bytes of earlier files plus `done` of this one). 0 while unknown.
int64_t overallTotal(int64_t expected, int64_t before, int64_t done, int64_t partTotal, bool lastPart);
// From yt-dlp's error output: a short message for the UI and whether
// trying again later can help.
bool retryable(const std::string& err, std::string& message);
// The error says the video needs a signed-in account: an age check,
// members only, or private. A bot check does not count.
bool needsAccount(const std::string& err);
// --cookies-from-browser for Firefox. SteamOS desktop mode installs
// Firefox from Flathub, so its profile folder under `home`/.var/app is
// named when it exists; otherwise yt-dlp looks in its usual places.
std::vector<std::string> cookiesArgs(const std::string& home);

}  // namespace ytdlp

// Runs yt-dlp for resolves and downloads. Worker threads only.
class YtdlpSource : public WebSource {
 public:
  explicit YtdlpSource(MediaTools* tools) : tools_(tools) {}
  int maxHeight = 1080;  // for playing, and downloads that do not say
  // Resolves a page address. `error` is a short message on failure.
  bool resolve(const std::string& url, WebVideo& out, std::string& error,
               const std::shared_ptr<std::atomic<bool>>& cancel = nullptr);
  Result fetch(Job& job, std::string& error) override;

 private:
  // Runs a resolve; with the cookies fallback on and an account error,
  // once more with Firefox's cookies (`usedCookies` then set).
  ProcessResult runResolve(const std::vector<std::string>& base, const std::string& url, int height,
                           const std::shared_ptr<std::atomic<bool>>& cancel, bool& usedCookies);
  MediaTools* tools_;
};

}  // namespace mt::media
