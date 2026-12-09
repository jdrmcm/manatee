// Media addresses typed or pasted by the user, and the ids of items that
// come from them. Pure functions.
//
// Items that do not come from the Jellyfin server have ids of their own:
//   yt:<video id>              a YouTube video
//   web:<extractor>:<id>       another site yt-dlp knows
//   web:url:<hash>             a direct media file or stream
//   web:file:<hash>            a file on the headset (media/local_files.h)
//   ytc:<channel id>           a YouTube channel (not playable)
//   ytp:<playlist id>          a YouTube playlist (not playable)
// The repository keeps them away from the server (no reports, no sync).
#pragma once

#include <cstdint>
#include <string>

namespace mt::media {

enum class UrlKind {
  Invalid,
  File,      // a media file by its extension (.mp4, .mkv, ...): plain HTTP
  Manifest,  // an HLS or DASH playlist (.m3u8, .mpd)
  Page,      // anything else on http(s): yt-dlp works out what it holds
};

struct MediaUrl {
  UrlKind kind = UrlKind::Invalid;
  std::string url;        // trimmed, with a scheme
  std::string youtubeId;  // the video id for YouTube video addresses
  std::string ext;        // File and Manifest: the extension, lower case
  bool valid() const { return kind != UrlKind::Invalid; }
};

// Accepts surrounding spaces and a missing "https://" ("youtu.be/xyz").
// Without MANATEE_YOUTUBE a YouTube address is a Page like any other.
MediaUrl classifyUrl(const std::string& text);

#if MANATEE_YOUTUBE
// The 11 character video id from a YouTube address (watch, youtu.be,
// shorts, live, embed, music), or empty.
std::string youtubeVideoId(const std::string& url);
#endif

bool isWebId(const std::string& id);
bool isYoutubeId(const std::string& id);
// The YouTube video id of a "yt:" item id, else empty.
std::string youtubeIdOf(const std::string& itemId);
bool isYoutubeChannelId(const std::string& id);
std::string youtubeChannelItemId(const std::string& channelId);  // "UC..." -> "ytc:UC..."
bool isYoutubePlaylistId(const std::string& id);
std::string youtubePlaylistItemId(const std::string& playlistId);  // "PL..." -> "ytp:PL..."
#if MANATEE_YOUTUBE
// The watch page of a YouTube video id.
std::string youtubeWatchUrl(const std::string& videoId);
#endif
// When a stream address stops working, in Unix seconds: its "expire"
// value (YouTube's googlevideo addresses carry one, in the query or the
// path), else six hours after `now`.
int64_t streamExpiry(const std::string& url, int64_t now);
#if MANATEE_YOUTUBE
// Id for an item from yt-dlp's extractor name and its own id.
std::string webItemId(const std::string& extractor, const std::string& id);
#endif
// Id for a direct file or stream address.
std::string directItemId(const std::string& url);

}  // namespace mt::media
