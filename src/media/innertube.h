// YouTube's own JSON API (InnerTube), called as the YouTube web site calls
// it: request bodies, and the mapping from its answers to items. Pure
// functions with tests on trimmed sample answers; no network here.
//
// The web client (WEB) is used without an account, with an anonymous
// visitor id YouTube hands out in its first answer. The client's name and
// version live in kWebClient only. When YouTube stops answering an old
// version, bump it there; the current one is INNERTUBE_CLIENT_VERSION in
// the source of www.youtube.com.
//
// Answers are walked for the pieces the app knows (videoRenderer,
// lockupViewModel, channel headers, continuation items, comment threads)
// wherever they sit, so a moved shelf or section does not break a page.
// What does not parse is left out.
//
// Signed in, pages go through the TV client (TVHTML5) with the account's
// OAuth token: YouTube refuses OAuth tokens from WEB. Its answers use the
// TV layouts (tvBrowseRenderer, shelves of tileRenderer, a secondary nav
// for subscriptions, a two column playlist page); parseTv* read them.
#pragma once

#include <string>
#include <vector>

#include "media/model.h"

namespace mt::media {

// Videos and channels in the order YouTube gave them. `more` is the token
// for the next part of the list, empty at the end.
struct YtFeed {
  std::vector<Item> items;
  std::string more;
};

// One of a list's sort orders: a channel's videos (Latest, Popular,
// Oldest), a video's comments (Top, Newest).
struct YtSort {
  std::string label, token;
  bool selected = false;
};

// Where a video's comments start, from its `next` answer.
struct YtCommentsInfo {
  std::string token;    // the first page, in the selected sort
  std::string count;    // "10M", as YouTube words it; may be empty
  std::string message;  // "Comments are turned off.", when YouTube says so
  std::vector<YtSort> sorts;
};

// A video's page: the video (title, views, date, description), its
// channel, related videos and where its comments start.
struct YtVideoPage {
  Item video;
  Item channel;
  std::vector<Item> related;
  std::string more;
  YtCommentsInfo comments;
};

// One comment or reply.
struct YtComment {
  std::string id;
  std::string author;     // "@name"
  std::string authorId;   // channel id
  ImageRef avatar;        // web image
  std::string avatarFile; // a saved copy (comments kept with a download), else empty
  std::string published;  // "6 years ago", "2 days ago (edited)"
  std::string text;       // with line breaks
  std::string likes;      // "4.8M", empty for none
  std::string replies;    // "985", empty for none
  std::string pinned;     // "Pinned by @name", empty if not pinned
  std::string heart;      // who hearted it ("@name"), empty if nobody
  bool byCreator = false; // written by the video's channel
  bool verified = false;
  std::string repliesToken;
};

// A page of comments or replies. `more` continues the list.
struct YtComments {
  std::vector<YtComment> items;
  std::string more;
  std::vector<YtSort> sorts;  // only in some answers; the video page has them
  std::string count;
  std::string message;        // YouTube's own words when there are none to show
  bool saved = false;         // the first page kept with a download
};

// A playlist's page (Watch Later and the user's own lists included).
struct YtPlaylistPage {
  Item playlist;  // name, channel, views ("55 videos  ·  13M views"), thumb
  std::vector<Item> videos;
  std::string more;
};

// The signed-in subscriptions page: the newest videos of every channel,
// and the channels themselves.
struct YtSubscriptions {
  YtFeed videos;
  std::vector<Item> channels;
};

struct YtChannelPage {
  Item channel;  // name, avatar (primary), banner (backdrop), subscribers (views), description
  std::vector<Item> videos;
  std::string more;
  std::vector<YtSort> sorts;
};

namespace innertube {

struct Client {
  const char* name;       // clientName
  const char* id;         // X-YouTube-Client-Name
  const char* version;    // clientVersion
  const char* userAgent;  // what the web site would send it with
  const char* hl;         // interface language
  const char* gl;         // region
};
extern const Client kWebClient;
// The YouTube TV app's client, for signed-in pages. Its version is
// INNERTUBE_CLIENT_VERSION in the source of youtube.com/tv.
extern const Client kTvClient;

// Channel page parameters for the Videos tab.
constexpr const char* kVideosTab = "EgZ2aWRlb3PyBgQKAjoA";

// https://www.youtube.com, or MATINEE_YOUTUBE_URL when set (tests and
// scripted runs point it at a fake server).
const std::string& base();
std::string endpointUrl(const std::string& endpoint);  // "search" -> https://www.youtube.com/youtubei/v1/search?...
std::vector<std::string> headers(const std::string& visitorData);
std::string searchBody(const std::string& query, const std::string& visitorData);
std::string nextBody(const std::string& videoId, const std::string& visitorData);
std::string browseBody(const std::string& browseId, const std::string& params, const std::string& visitorData);
std::string continuationBody(const std::string& token, const std::string& visitorData);

// The TV client, signed in: headers with the OAuth access token, and
// bodies for browse, its continuations and the account list.
std::vector<std::string> tvHeaders(const std::string& accessToken);
std::string tvBrowseBody(const std::string& browseId, const std::string& params = {});
std::string tvContinuationBody(const std::string& token);
std::string accountsListBody();
// Browse ids of the signed-in pages.
constexpr const char* kTvHome = "default";  // the TV app's home; FEwhat_to_watch answers the same
constexpr const char* kTvSubscriptions = "FEsubscriptions";
constexpr const char* kTvWatchLater = "VLWL";
constexpr const char* kTvPlaylists = "FEplaylist_aggregation";
constexpr const char* kTvHistory = "FEhistory";

// The anonymous visitor id in an answer, empty if none.
std::string visitorData(const std::string& body);
// False when the text is not an InnerTube answer at all.
bool parseSearch(const std::string& body, YtFeed& out);
bool parseNext(const std::string& body, YtVideoPage& out);
bool parseChannel(const std::string& body, YtChannelPage& out);
// The next part of any list (search, related, channel videos, a sort).
bool parseMore(const std::string& body, YtFeed& out);
// A page of comments or replies (a `next` continuation). Comment text,
// authors and counts sit in frameworkUpdates' entity mutations, found by
// the keys the threads carry; the older commentRenderer shape works too.
bool parseComments(const std::string& body, YtComments& out);

// TV layouts. Videos, playlists and channels from tiles anywhere in the
// answer (Shorts and ads left out), and the token for the next part of the
// page (the section list's or grid's, not a single shelf's). Continuation
// answers read too.
bool parseTvFeed(const std::string& body, YtFeed& out);
bool parseTvSubscriptions(const std::string& body, YtSubscriptions& out);
bool parseTvPlaylist(const std::string& body, YtPlaylistPage& out);
// The signed-in account's name, handle and picture (the selected one).
bool parseAccount(const std::string& body, std::string& name, std::string& handle, std::string& photo);
// The channel id in a subscriptions tab's params, empty if none.
std::string channelIdInParams(const std::string& params);

// "1:02:03" -> 3723 seconds; 0 if it is not a clock.
double parseClock(const std::string& s);
// 1234567 -> "1.2M views"; 0 or less gives "".
std::string viewsText(double views);
// "20050423" -> "Apr 23, 2005".
std::string dateText(const std::string& yyyymmdd);

}  // namespace innertube

// Local store format (JSON text).
std::string serialize(const YtFeed& v);
std::string serialize(const YtVideoPage& v);
std::string serialize(const YtChannelPage& v);
std::string serialize(const YtComments& v);
std::string serialize(const YtPlaylistPage& v);
std::string serialize(const YtSubscriptions& v);
bool deserialize(const std::string& s, YtFeed& v);
bool deserialize(const std::string& s, YtVideoPage& v);
bool deserialize(const std::string& s, YtChannelPage& v);
bool deserialize(const std::string& s, YtComments& v);
bool deserialize(const std::string& s, YtPlaylistPage& v);
bool deserialize(const std::string& s, YtSubscriptions& v);

}  // namespace mt::media
