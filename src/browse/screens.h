// Screen constructors.
#pragma once

#include <memory>

#include "browse/browser.h"

namespace mt::browse {

std::unique_ptr<Screen> makeHomeScreen(Browser& b);
std::unique_ptr<Screen> makeSignInScreen(Browser& b);
std::unique_ptr<Screen> makeDetailScreen(Browser& b, const media::Item& item);
// A show page opened on a season with one episode focused.
std::unique_ptr<Screen> makeShowScreen(Browser& b, const media::Item& show, const std::string& seasonId,
                                       const std::string& episodeId);
std::unique_ptr<Screen> makeLibraryScreen(Browser& b, const media::Item& library);
// A person: photo, biography, their titles in the library, and with Seerr
// the rest of their work.
std::unique_ptr<Screen> makePersonScreen(Browser& b, const media::Person& person, const media::ImageRef& backdrop);
std::unique_ptr<Screen> makeSearchScreen(Browser& b);
// All downloads, or one show's when `show` is given.
std::unique_ptr<Screen> makeDownloadsScreen(Browser& b, const media::Item* show);
// The user's Seerr requests.
std::unique_ptr<Screen> makeRequestsScreen(Browser& b);
// Links Seerr with the Jellyfin session; skippable.
std::unique_ptr<Screen> makeLinkSeerrScreen(Browser& b);
// Main and local addresses of Jellyfin and Seerr.
std::unique_ptr<Screen> makeServerScreen(Browser& b);
// A pasted or typed media address: Play or Download; the yt-dlp version.
std::unique_ptr<Screen> makeMediaUrlScreen(Browser& b);
// Appearance, screen placement, server and playback settings.
std::unique_ptr<Screen> makeSettingsScreen(Browser& b);
// The licence texts and the address of the source code.
std::unique_ptr<Screen> makeLicencesScreen(Browser& b);
// First run: what Manatee is and the ways in (browse/start.h).
std::unique_ptr<Screen> makeWelcomeScreen(Browser& b);
// Video files on the headset, a card or a USB drive.
std::unique_ptr<Screen> makeFilesScreen(Browser& b);
// How to mirror an iPhone; turns AirPlay on.
std::unique_ptr<Screen> makeAirplayScreen(Browser& b);
#if MANATEE_YOUTUBE
// YouTube (see media/youtube_repository.h): the tab, search, a video's
// page and a channel's page. Offline they show downloads only.
std::unique_ptr<Screen> makeYoutubeScreen(Browser& b);
std::unique_ptr<Screen> makeYoutubeSearchScreen(Browser& b);
std::unique_ptr<Screen> makeYoutubeVideoScreen(Browser& b, const media::Item& video);
std::unique_ptr<Screen> makeYoutubeChannelScreen(Browser& b, const media::Item& channel);
std::unique_ptr<Screen> makeYoutubeCommentsScreen(Browser& b, const media::Item& video,
                                                  const media::YtCommentsInfo& info);
// Signed in to YouTube: the TV code sign-in, a feed as a grid, a playlist.
std::unique_ptr<Screen> makeYoutubeSignInScreen(Browser& b);
// Link with TV code, for casting from a phone.
std::unique_ptr<Screen> makeYoutubeLinkScreen(Browser& b);
std::unique_ptr<Screen> makeYoutubeFeedScreen(Browser& b, media::YtFeedKind kind);
std::unique_ptr<Screen> makeYoutubePlaylistScreen(Browser& b, const media::Item& playlist);
#endif

}  // namespace mt::browse
