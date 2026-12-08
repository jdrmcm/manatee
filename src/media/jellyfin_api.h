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

// The item whose library is looked up: the show for episodes and seasons.
std::string libraryKey(const Item& item);
// /Items/{id}/Ancestors: the library (CollectionFolder) id, empty if none.
std::string ancestorsPath(const std::string& id, const std::string& userId);
std::string parseLibraryId(const nlohmann::json& ancestors);
// A random sample of a library's movies and episodes with their streams,
// and the audio and subtitle languages in it, most common first.
std::string languagesPath(const std::string& libraryId, const std::string& userId);
LibraryLanguages parseLanguages(const nlohmann::json& j);

// More on a detail page. Similar titles; local trailers or special
// features; every box set (to find the one with the film's TMDB
// collection id) and a box set's films, oldest first.
std::string similarPath(const std::string& id, const std::string& userId);
std::string extrasPath(const std::string& id, const std::string& userId, bool trailers);
std::string boxSetsPath(const std::string& userId);
Item findBoxSet(const nlohmann::json& boxSets, const std::string& collectionTmdbId);
std::string boxSetItemsPath(const std::string& boxSetId, const std::string& userId);
// A person's films and shows in the library, newest first, with People
// so the person's part can be read; and people by name.
std::string personItemsPath(const std::string& personId, const std::string& userId);
std::string personSearchPath(const std::string& name, const std::string& userId);
// Items with `details.credit` set to the person's part (the character, or
// the job) and their people dropped.
std::vector<Item> parsePersonItems(const nlohmann::json& j, const std::string& personId);

// Path and query (no host) for one page of a library grid.
std::string libraryPath(const LibraryQuery& q, const std::string& userId);

// The device name the server shows (in the phone's cast list too):
// "matinee (Steam Frame)" on the headset build, "matinee (Linux)" on the
// desktop one.
std::string deviceName();

// The "Authorization: MediaBrowser ..." header. `token` may be empty.
std::string authHeader(const std::string& deviceName, const std::string& deviceId, const std::string& version,
                       const std::string& token);

// Adds what remote controls read to a playback report body: volume, mute,
// the audio and subtitle streams, and the queue.
void addPlayerReport(nlohmann::json& body, const PlayerReport& r);

}  // namespace mt::media::jf
