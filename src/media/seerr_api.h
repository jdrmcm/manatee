// Seerr JSON to model mapping, the merge of library and Seerr search
// results, and request answers. Pure functions, no I/O, so they can be
// tested against canned responses. Shapes follow Seerr 3.5 (its OpenAPI
// file, seerr-api.yml, and server/models).
#pragma once

#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "media/model.h"

namespace mt::media::seerr {

// Seerr's numbers (server/constants/media.ts).
enum MediaStatus { kUnknown = 1, kPending, kProcessing, kPartlyAvailable, kAvailable, kBlocklisted, kDeleted };
enum RequestState { kRequestPending = 1, kRequestApproved, kRequestDeclined, kRequestFailed, kRequestCompleted };

// Permission bits used here (server/lib/permissions.ts).
constexpr unsigned kAdmin = 2, kRequest = 32, kRequestMovie = 262144, kRequestTv = 524288;

// State of a title from its `mediaInfo` (may be null or missing).
RequestInfo parseMediaInfo(const nlohmann::json& mediaInfo);
// State of one request from GET /request or POST /request.
RequestInfo parseRequestState(const nlohmann::json& request);

// One search or discover result. Kind Other for people and collections.
Item parseResult(const nlohmann::json& r);
// A page of results ({"results": [...]}); people and collections left out.
std::vector<Item> parseResults(const nlohmann::json& page);
// GET /movie/{id} and GET /tv/{id}.
Item parseMovie(const nlohmann::json& j);
Item parseTv(const nlohmann::json& j);
// Season items of a show (for the season tabs), from GET /tv/{id}.
std::vector<Item> parseSeasonItems(const nlohmann::json& tv);
// Episodes from GET /tv/{id}/season/{n}.
std::vector<Item> parseEpisodes(const nlohmann::json& season, const std::string& tvId);
// GET /movie/{id}/ratingscombined (Rotten Tomatoes and IMDb) and
// GET /tv/{id}/ratings (Rotten Tomatoes).
Ratings parseMovieRatings(const nlohmann::json& j);
Ratings parseTvRatings(const nlohmann::json& j);
// GET /person/{id}: an item of kind Person with id "tmdbp:<id>".
Item parsePerson(const nlohmann::json& j);
// GET /person/{id}/combined_credits: movies and shows, each once with the
// person's parts in `details.credit`, newest first.
std::vector<Item> parseCredits(const nlohmann::json& j);

// GET /request: titles without names yet (the list carries ids only).
std::vector<Item> parseRequests(const nlohmann::json& page);

// GET /auth/me and GET /user/{id}/quota.
RequestAccess parseAccess(const nlohmann::json& user, const nlohmann::json& quota);
// POST /request answer, by status and body.
RequestOutcome parseRequestAnswer(int status, const std::string& body);

// Library results first, then Seerr results not already among them
// (matched by TMDB or TVDB id, or by Seerr's link to the library item).
std::vector<SearchResult> mergeSearch(const std::vector<SearchResult>& library, const std::vector<Item>& seerr);

// TMDB size name ("w342") for an artwork ref drawn `width` pixels wide.
std::string tmdbSize(ImageKind kind, int width);
// "connect.sid=..." from Set-Cookie values, empty if missing.
std::string sessionCookie(const std::vector<std::string>& setCookies);
// A status as one short word for the UI.
const char* statusWord(RequestStatus s);

}  // namespace mt::media::seerr
