// Screen constructors.
#pragma once

#include <memory>

#include "browse/browser.h"

namespace mt::browse {

std::unique_ptr<Screen> makeHomeScreen(Browser& b);
std::unique_ptr<Screen> makeSignInScreen(Browser& b);
std::unique_ptr<Screen> makeDetailScreen(Browser& b, const media::Item& item);
std::unique_ptr<Screen> makeLibraryScreen(Browser& b, const media::Item& library);
std::unique_ptr<Screen> makeSearchScreen(Browser& b);
// All downloads, or one show's when `show` is given.
std::unique_ptr<Screen> makeDownloadsScreen(Browser& b, const media::Item* show);
// The user's Seerr requests.
std::unique_ptr<Screen> makeRequestsScreen(Browser& b);
// Links Seerr with the Jellyfin session; skippable.
std::unique_ptr<Screen> makeLinkSeerrScreen(Browser& b);

}  // namespace mt::browse
