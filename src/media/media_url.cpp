#include "media/media_url.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mt::media {

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

bool idChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_'; }

// The 11 id characters at the start of `s`, or empty.
std::string takeId(const std::string& s) {
  size_t n = 0;
  while (n < s.size() && idChar(s[n])) ++n;
  return n == 11 ? s.substr(0, 11) : std::string();
}

struct Parts {
  std::string host, path, query;  // host lower case, without "www." or "m."
};

Parts split(const std::string& url) {
  Parts p;
  size_t start = url.find("://");
  start = start == std::string::npos ? 0 : start + 3;
  size_t end = url.find_first_of("/?#", start);
  p.host = lower(url.substr(start, end == std::string::npos ? std::string::npos : end - start));
  if (auto at = p.host.rfind('@'); at != std::string::npos) p.host = p.host.substr(at + 1);
  if (auto colon = p.host.find(':'); colon != std::string::npos) p.host = p.host.substr(0, colon);
  for (const char* pre : {"www.", "m.", "music."})
    if (p.host.rfind(pre, 0) == 0) p.host = p.host.substr(std::char_traits<char>::length(pre));
  if (end == std::string::npos) return p;
  size_t q = url.find('?', end), h = url.find('#', end);
  size_t pathEnd = std::min(q, h);
  p.path = url.substr(end, pathEnd == std::string::npos ? std::string::npos : pathEnd - end);
  if (q != std::string::npos && (h == std::string::npos || q < h))
    p.query = url.substr(q + 1, h == std::string::npos ? std::string::npos : h - q - 1);
  return p;
}

std::string queryValue(const std::string& query, const std::string& key) {
  size_t pos = 0;
  while (pos <= query.size()) {
    size_t amp = query.find('&', pos);
    std::string pair = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
    if (pair.rfind(key + "=", 0) == 0) return pair.substr(key.size() + 1);
    if (amp == std::string::npos) break;
    pos = amp + 1;
  }
  return {};
}

}  // namespace

#if MANATEE_YOUTUBE
std::string youtubeVideoId(const std::string& url) {
  Parts p = split(url);
  if (p.host == "youtu.be") return takeId(p.path.size() > 1 ? p.path.substr(1) : "");
  if (p.host != "youtube.com" && p.host != "youtube-nocookie.com") return {};
  if (p.path == "/watch") return takeId(queryValue(p.query, "v"));
  for (const char* pre : {"/shorts/", "/live/", "/embed/", "/v/", "/e/"})
    if (p.path.rfind(pre, 0) == 0) return takeId(p.path.substr(std::char_traits<char>::length(pre)));
  return {};
}
#endif

MediaUrl classifyUrl(const std::string& text) {
  MediaUrl m;
  std::string s = trim(text);
  if (s.empty()) return m;
  for (char c : s)
    if (std::isspace(static_cast<unsigned char>(c)) || std::iscntrl(static_cast<unsigned char>(c))) return m;
  std::string l = lower(s);
  if (l.rfind("http://", 0) != 0 && l.rfind("https://", 0) != 0) {
    if (l.find("://") != std::string::npos) return m;  // ftp, file, ...: not ours
    s = "https://" + s;
  }
  Parts p = split(s);
  // A host needs a dot (or is localhost) and no odd characters.
  if (p.host.empty() || (p.host.find('.') == std::string::npos && p.host != "localhost")) return m;
  for (char c : p.host)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-') return m;
  m.url = s;
#if MANATEE_YOUTUBE
  m.youtubeId = youtubeVideoId(s);
#endif
  std::string path = lower(p.path);
  size_t slash = path.rfind('/'), dot = path.rfind('.');
  std::string ext = dot != std::string::npos && (slash == std::string::npos || dot > slash) ? path.substr(dot + 1) : "";
  static const char* files[] = {"mp4", "m4v", "mkv", "webm", "mov", "avi", "ts", "m2ts", "mpg", "mpeg",
                                "wmv", "flv", "ogv", "mp3", "m4a", "flac", "ogg", "opus", "wav"};
  if (m.youtubeId.empty()) {
    if (ext == "m3u8" || ext == "mpd") {
      m.kind = UrlKind::Manifest;
      m.ext = ext;
      return m;
    }
    for (const char* f : files)
      if (ext == f) {
        m.kind = UrlKind::File;
        m.ext = ext;
        return m;
      }
  }
  m.kind = UrlKind::Page;
  return m;
}

bool isWebId(const std::string& id) { return id.rfind("web:", 0) == 0 || id.rfind("yt:", 0) == 0; }

bool isYoutubeId(const std::string& id) { return id.rfind("yt:", 0) == 0; }

std::string youtubeIdOf(const std::string& itemId) { return isYoutubeId(itemId) ? itemId.substr(3) : std::string(); }

bool isYoutubeChannelId(const std::string& id) { return id.rfind("ytc:", 0) == 0; }

std::string youtubeChannelItemId(const std::string& channelId) { return "ytc:" + channelId; }

bool isYoutubePlaylistId(const std::string& id) { return id.rfind("ytp:", 0) == 0; }

std::string youtubePlaylistItemId(const std::string& playlistId) { return "ytp:" + playlistId; }

int64_t streamExpiry(const std::string& url, int64_t now) {
  for (const char* key : {"expire=", "/expire/"}) {
    size_t at = url.find(key);
    if (at == std::string::npos) continue;
    // "expire=" must start a query parameter.
    if (key[0] == 'e' && (at == 0 || (url[at - 1] != '?' && url[at - 1] != '&'))) continue;
    int64_t v = std::strtoll(url.c_str() + at + std::strlen(key), nullptr, 10);
    if (v > 1000000000) return v;
  }
  return now + 6 * 3600;
}

#if MANATEE_YOUTUBE
std::string youtubeWatchUrl(const std::string& videoId) { return "https://www.youtube.com/watch?v=" + videoId; }

std::string webItemId(const std::string& extractor, const std::string& id) {
  std::string e = lower(extractor);
  if (e == "youtube") return "yt:" + id;
  std::string clean;
  for (char c : e) clean += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
  return "web:" + (clean.empty() ? std::string("site") : clean) + ":" + id;
}
#endif

std::string directItemId(const std::string& url) {
  // FNV-1a, 64 bits: stable across runs and builds.
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : url) {
    h ^= c;
    h *= 1099511628211ull;
  }
  char buf[17];
  std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
  return std::string("web:url:") + buf;
}

}  // namespace mt::media
