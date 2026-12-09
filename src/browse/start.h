// Ways in without a server: the welcome page on first run, the choice
// cards it shares with the home page while signed out, the Files page and
// the AirPlay page.
#pragma once

#include "browse/browser.h"

namespace mt::browse {

// A large card for one way in: an icon in a round well, a title and a
// line under it. Lifts and glows like the other cards.
class ChoiceCard : public ui::Node {
 public:
  static constexpr float kWidth = 396, kHeight = 340;
  ChoiceCard(ui::Icon icon, std::string title, std::string detail);
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;

 private:
  ui::Icon icon_;
  std::string title_, detail_;
};

// Adds the choice cards to `row`: Sign in to Jellyfin (when `signIn`),
// Play files on this headset, Paste a media URL, and Mirror an iPhone when
// this build can receive AirPlay. `before` runs first when one is picked
// (the welcome page clears itself away). Returns the first card.
ui::Node* addStartChoices(Browser& b, ui::Node* row, bool signIn, std::function<void()> before = nullptr);

}  // namespace mt::browse
