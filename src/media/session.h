// A signed-in Jellyfin session, saved as JSON in the config folder with
// owner-only permissions.
#pragma once

#include <string>

namespace mt::media {

struct Session {
  std::string serverUrl;  // no trailing slash
  std::string serverId, serverName;
  std::string userId, userName;
  std::string accessToken;
  std::string deviceId;
  bool valid() const { return !serverUrl.empty() && !userId.empty() && !accessToken.empty(); }
  // Short, stable name for this server and user, safe for file names.
  std::string cacheKey() const;
};

bool loadSession(const std::string& path, Session& out);
bool saveSession(const std::string& path, const Session& s);  // mode 0600
void removeSession(const std::string& path);

// The development session file: keys jellyfin_url, user_id, access_token,
// device_id.
bool loadDevSession(const std::string& path, Session& out);

// Writes `text` to `path` with owner-only permissions, through a temp file.
bool writePrivate(const std::string& path, const std::string& text);

// Random id for this install, kept in `path` (created on first use).
std::string deviceIdFor(const std::string& path);

// "http://host:8096/" and "host:8096" both become "http://host:8096".
std::string normalizeServerUrl(const std::string& typed);

}  // namespace mt::media
