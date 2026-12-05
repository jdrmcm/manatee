// Jellyfin JSON to model mapping and request paths. Pure functions, no I/O,
// so they can be tested against canned responses.
#pragma once

#include <cstdint>
#include <string>

#include <nlohmann/json_fwd.hpp>

#include "media/model.h"

namespace mt::media::jf {

constexpr double kTicksPerSecond = 10000000.0;
inline double ticksToSeconds(int64_t t) { return double(t) / kTicksPerSecond; }
inline int64_t secondsToTicks(double s) { return int64_t(s * kTicksPerSecond); }

// Fields asked for in lists and on detail pages.
extern const char* kListFields;
extern const char* kDetailFields;

Item parseItem(const nlohmann::json& j);
// Accepts {"Items": [...]} or a bare array.
std::vector<Item> parseItems(const nlohmann::json& j);
ItemPage parsePage(const nlohmann::json& j, int start);
std::vector<std::string> parseNames(const nlohmann::json& j);  // genres list
TrickplayInfo parseTrickplay(const nlohmann::json& item, const std::string& mediaSourceId);
UserState parseUserData(const nlohmann::json& j);

// Path and query (no host) for one page of a library grid.
std::string libraryPath(const LibraryQuery& q, const std::string& userId);

// The "Authorization: MediaBrowser ..." header. `token` may be empty.
std::string authHeader(const std::string& deviceName, const std::string& deviceId, const std::string& version,
                       const std::string& token);

}  // namespace mt::media::jf
