// The welcome page (first run: no server, nothing used yet), the choice
// cards it shares with the signed-out home page, and the AirPlay page.
#include "browse/start.h"

#include <cmath>

#include "browse/screens.h"
#include "ui/style.h"
#include "ui/text.h"

namespace mt::browse {

using namespace ui;

// ---------------------------------------------------------------- ChoiceCard

ChoiceCard::ChoiceCard(Icon icon, std::string title, std::string detail)
    : icon_(icon), title_(std::move(title)), detail_(std::move(detail)) {
  focusable = true;
}

Vec2 ChoiceCard::measureContent(FontSystem&) { return {kWidth, kHeight}; }

void ChoiceCard::drawSelf(Painter& p) {
  const Theme& th = theme();
  Look k = lookOf(*this);
  Rect r = liftedRect(frame, k, 1.04f);
  float s = r.w / std::max(1.f, frame.w);
  float radius = th.radiusCard * s;
  drawElevation(p, r, radius, k.lift, true);
  drawTileBack(p, r, radius, k);

  float pad = 36 * s;
  float well = 42 * s;
  Vec2 ic{r.x + pad + well, r.y + pad + well};
  p.circle(ic, well, wellColor(false, k.lift));
  drawIcon(p, icon_, ic, 40 * s, mix(th.text, th.accent, k.lift));

  // The text at the card's scale, so it grows with the lift.
  float x = r.x + pad;
  float y = ic.y + well + 54 * s;
  int tpx = int(std::round(look::kRowTitle * s));
  TextLayout title = layoutText(p.fonts(), title_, tpx, FontWeight::SemiBold, r.w - 2 * pad, 2);
  for (auto& l : title.lines) {
    p.text(l, {std::round(x), std::round(y)}, th.text);
    y += tpx * 1.22f;
  }
  int px = int(std::round(look::kSmall * s + 1));
  TextLayout lines = layoutText(p.fonts(), detail_, px, FontWeight::Regular, r.w - 2 * pad, 3);
  y += 6 * s;
  for (auto& l : lines.lines) {
    p.text(l, {std::round(x), std::round(y)}, th.textDim);
    y += px * 1.38f;
  }
}

// ---------------------------------------------------------------- choices

Node* addStartChoices(Browser& b, Node* row, bool signIn, std::function<void()> before) {
  Node* first = nullptr;
  auto add = [&](Icon icon, const char* title, const char* detail, std::function<void()> go) {
    auto* c = row->add<ChoiceCard>(icon, title, detail);
    c->onActivate = [&b, before, go] {
      if (!before) return go();
      // `before` may drop the page this card is on: not from its own call.
      b.host().mainQueue().post([before, go] {
        before();
        go();
      });
    };
    if (!first) first = c;
  };
  if (signIn)
    add(Icon::Server, "Sign in to Jellyfin", "Browse and play the films and shows on your own server.",
        [&b] { b.host().signIn(); });
  add(Icon::Folder, "Play files on this headset", "Videos in the Videos folder, on a microSD card or a USB drive.",
      [&b] { b.openFiles(); });
  add(Icon::Link, "Paste a media URL", "Play or download a video file or stream by its address.",
      [&b] { b.openMediaUrl(); });
  BrowserHost::AirplayStatus a = b.host().airplayStatus();
  if (a.available && a.installed)
    add(Icon::Phone, "Mirror an iPhone", "Show an iPhone or iPad screen here, over AirPlay.", [&b] { b.openAirplay(); });
  return first;
}

namespace {

// A large icon in a round well, over a page.
class IconMark : public Node {
 public:
  explicit IconMark(Icon icon) : icon_(icon) { width = height = 128; }
  void drawSelf(Painter& p) override {
    Vec2 c = frame.center();
    p.circle(c, 64, theme().well);
    drawIcon(p, icon_, c, 64, theme().text);
  }

 private:
  Icon icon_;
};

// ---------------------------------------------------------------- welcome

class WelcomeScreen : public Screen {
 public:
  explicit WelcomeScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Column;
    root_->align = Align::Center;
    root_->justify = Align::Center;
    root_->height = Browser::kHeight;
    root_->padding = Insets{0, 0, 0, 40};
    root_->gap = 22;
    root_->add<Label>("Welcome to Manatee", look::kHero, FontWeight::SemiBold);
    auto* line = root_->add<Label>("Films and shows on a big screen, wherever you are.", look::kBody);
    line->color = theme().textCopy;
    Node* gap = root_->add<Node>();
    gap->height = 52;
    Node* row = root_->add<Node>();
    row->axis = Axis::Row;
    row->gap = 28;
    // Leaves the welcome page for home, so back from what was picked goes
    // there.
    first_ = addStartChoices(b_, row, true, [this] {
      b_.host().welcomeSeen();
      b_.reset(makeHomeScreen(b_));
    });
    Node* gap2 = root_->add<Node>();
    gap2->height = 34;
    auto* later = root_->add<Label>("You can do the others later, from home or Settings.", look::kSmall);
    later->color = theme().textFaint;
  }

  Node* initialFocus() override { return first_; }

 private:
  Node* first_ = nullptr;
};

// ---------------------------------------------------------------- AirPlay

class AirplayScreen : public Screen {
 public:
  explicit AirplayScreen(Browser& b) : Screen(b) {}

  void build() override {
    // Opening this page is asking for it.
    b_.host().setAirplay(true);
    root_->axis = Axis::Column;
    root_->align = Align::Center;
    root_->justify = Align::Center;
    root_->height = Browser::kHeight;
    root_->padding = Insets{0, 0, 0, 60};
    root_->gap = 26;
    root_->add<IconMark>(Icon::Phone);
    root_->add<Label>("Mirror an iPhone", look::kTitle, FontWeight::SemiBold);
    auto* how = root_->add<Label>(
        "On the iPhone or iPad, open Control Center, tap Screen Mirroring, then pick Manatee. Both need to be on "
        "the same Wi-Fi.",
        look::kBody);
    how->setWrap(980, 3);
    how->textAlign = Align::Center;
    how->color = theme().textCopy;
    status_ = root_->add<Label>("", look::kBody, FontWeight::Medium);
    auto* note = root_->add<Label>("Apps that protect their video, such as Netflix, show black.", look::kSmall);
    note->color = theme().textFaint;
    Node* buttons = root_->add<Node>();
    buttons->axis = Axis::Row;
    buttons->gap = 18;
    buttons->padding = Insets{0, 18, 0, 0};
    done_ = buttons->add<ActionButton>(Icon::Check, "Done", ActionButton::Kind::Primary);
    done_->onActivate = [this] { b_.back(); };
    off_ = buttons->add<ActionButton>(Icon::Close, "Turn off", ActionButton::Kind::Secondary);
    off_->onActivate = [this] {
      b_.host().setAirplay(false);
      b_.back();
    };
    sync();
  }

  Node* initialFocus() override { return done_; }

  void update(float) override {
    if (b_.host().castVersion() != shown_) sync();
  }

 private:
  void sync() {
    shown_ = b_.host().castVersion();
    BrowserHost::AirplayStatus a = b_.host().airplayStatus();
    std::string t = !a.available ? "Needs the network"
                    : !a.installed ? "AirPlay is not part of this build"
                    : a.mirroring ? "Mirroring"
                    : a.running ? "Ready"
                    : a.error.empty() ? "Starting\xE2\x80\xA6"
                                      : "Not running: " + a.error;
    status_->setText(t);
    status_->accentColor = a.running;
    status_->color = theme().textDim;
    status_->invalidate();
  }

  Label* status_ = nullptr;
  ActionButton *done_ = nullptr, *off_ = nullptr;
  uint64_t shown_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeWelcomeScreen(Browser& b) { return std::make_unique<WelcomeScreen>(b); }
std::unique_ptr<Screen> makeAirplayScreen(Browser& b) { return std::make_unique<AirplayScreen>(b); }

}  // namespace mt::browse
