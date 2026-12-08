#include "browse/browser.h"

#include <cmath>

#include "browse/screens.h"
#include "media/media_url.h"

namespace mt::browse {

using namespace ui;

// ---------------------------------------------------------------- nodes

// One screen's root: draws its subtree faded and shifted during transitions.
class Browser::ScreenRoot : public Node {
 public:
  float opacity = 1, offsetX = 0;
  void draw(Painter& p) override {
    if (!visible || opacity <= 0.002f) return;
    p.pushOpacity(opacity);
    p.pushOffset({std::round(offsetX), 0});
    Node::draw(p);
    p.popOffset();
    p.popOpacity();
  }
};

// The panel root: background, screens, then the blackout and spinner.
class Browser::Root : public Node {
 public:
  Browser* b = nullptr;
  void draw(Painter& p) override {
    drawPage(p, {0, 0, float(kWidth), float(kHeight)});
    Node::draw(p);
    drawPageOver(p, {0, 0, float(kWidth), float(kHeight)});
    float k = b->blackout_.value;
    if (k > 0.002f) p.rect({0, 0, float(kWidth), float(kHeight)}, 0, Color{0, 0, 0, k});
    if (b->loading_) drawSpinner(p, {kWidth * 0.5f, kHeight * 0.5f}, 34, b->spin_, Color::hex(0xF2F4F7DD));
  }
};

// ---------------------------------------------------------------- Screen

Screen::Screen(Browser& b) : b_(b) { root_ = b.makeScreenRoot(); }

Screen::~Screen() {
  *alive_ = false;
  b_.dropScreenRoot(root_);
}

media::Repository* Screen::repo() { return b_.host().repo(); }

// ---------------------------------------------------------------- Browser

Browser::Browser(BrowserHost* host, FocusManager* focus) : host_(host), focus_(focus) {
  addNodeObserver(this);
  auto root = std::make_unique<Root>();
  root->b = this;
  rootNode_ = root.get();
  rootNode_->parent = &panel.root;
  panel.root.children.push_back(std::move(root));
  rootNode_->width = kWidth;
  rootNode_->height = kHeight;
  transition_.duration = 0;
}

Browser::~Browser() {
  removeNodeObserver(this);
  focus_->forgetWithin(&panel.root);
  leaving_.reset();
  stack_.clear();
}

void Browser::nodeDestroyed(Node* n) {
  // A screen being popped is briefly a null entry here.
  for (auto& s : stack_)
    if (s && s->savedFocus == n) s->savedFocus = nullptr;
}

Node* Browser::makeScreenRoot() {
  ScreenRoot* r = rootNode_->add<ScreenRoot>();
  r->width = kWidth;
  r->height = kHeight;
  return r;
}

void Browser::dropScreenRoot(Node* n) {
  focus_->forgetWithin(n);
  rootNode_->removeChild(n);
}

void Browser::startTransition(bool forward) {
  forward_ = forward;
  transition_.start(0, 1, 0.26f);
}

void Browser::push(std::unique_ptr<Screen> s) {
  if (Screen* t = top()) {
    t->savedFocus = focus_->focused();
    covered_ = t;
  }
  leaving_.reset();
  stack_.push_back(std::move(s));
  Screen* n = stack_.back().get();
  n->build();
  n->built = true;
  focus_->setFocus(nullptr);
  startTransition(true);
  panel.root.invalidateLayout();
}

bool Browser::back() {
  if (Screen* t = top(); t && t->back()) return true;
  if (stack_.size() <= 1) return false;
  focus_->forgetWithin(stack_.back()->root());
  leaving_ = std::move(stack_.back());
  stack_.pop_back();
  covered_ = nullptr;
  Screen* t = top();
  t->root()->setVisible(true);
  t->resumed();
  focus_->setFocus(nullptr);
  restoreFocus();
  startTransition(false);
  panel.root.invalidateLayout();
  return true;
}

void Browser::replaceTop(std::unique_ptr<Screen> s) {
  if (stack_.empty()) return push(std::move(s));
  focus_->forgetWithin(stack_.back()->root());
  leaving_ = std::move(stack_.back());
  stack_.pop_back();
  covered_ = nullptr;
  stack_.push_back(std::move(s));
  Screen* n = stack_.back().get();
  n->build();
  n->built = true;
  focus_->setFocus(nullptr);
  startTransition(true);
  panel.root.invalidateLayout();
}

bool Browser::backTo(Screen* s) {
  size_t at = stack_.size();
  for (size_t i = 0; i < stack_.size(); ++i)
    if (stack_[i].get() == s) at = i;
  if (at + 1 >= stack_.size()) return false;
  covered_ = nullptr;
  focus_->forgetWithin(stack_.back()->root());
  leaving_ = std::move(stack_.back());
  stack_.pop_back();
  while (stack_.size() > at + 1) {
    focus_->forgetWithin(stack_.back()->root());
    stack_.pop_back();
  }
  s->root()->setVisible(true);
  s->resumed();
  focus_->setFocus(nullptr);
  restoreFocus();
  startTransition(false);
  panel.root.invalidateLayout();
  return true;
}

void Browser::reset(std::unique_ptr<Screen> s) {
  focus_->setFocus(nullptr);
  leaving_.reset();
  covered_ = nullptr;
  stack_.clear();
  stack_.push_back(std::move(s));
  stack_.back()->build();
  stack_.back()->built = true;
  startTransition(true);
  panel.root.invalidateLayout();
}

void QrView::setText(const std::string& s) {
  if (s == text_) return;
  text_ = s;
  code_ = s.empty() ? qr::Code{} : qr::encode(s);
  invalidate();
}

void QrView::drawSelf(Painter& p) {
  if (code_.size == 0) {
    p.rect(frame, 18, Color::hex(0x1A1D22FF));
    return;
  }
  p.rect(frame, 18, Color::hex(0xFFFFFFFF));
  int cells = code_.size + 8;  // four modules of quiet zone each side
  float m = std::floor(std::min(frame.w, frame.h) / cells);
  float x0 = std::round(frame.center().x - m * code_.size * 0.5f);
  float y0 = std::round(frame.center().y - m * code_.size * 0.5f);
  Color dark = Color::hex(0x000000FF);
  for (int y = 0; y < code_.size; ++y)
    for (int x = 0; x < code_.size; ++x)
      if (code_.dark(x, y)) p.rect({x0 + x * m, y0 + y * m, m, m}, 0, dark);
}

void Browser::showHome() { reset(makeHomeScreen(*this)); }
void Browser::showSignIn() { reset(makeSignInScreen(*this)); }
void Browser::openItem(const media::Item& item) {
  if (item.kind == media::ItemKind::Library) return openLibrary(item);
#if MATINEE_YOUTUBE
  if (media::isYoutubeId(item.id)) return openVideo(item);
  if (media::isYoutubeChannelId(item.id)) return openChannel(item);
  if (media::isYoutubePlaylistId(item.id)) return openPlaylist(item);
#endif
  push(makeDetailScreen(*this, item));
}
void Browser::replaceItem(const media::Item& item) { replaceTop(makeDetailScreen(*this, item)); }

void Browser::openShow(const media::Item& ep) {
  if (ep.seriesId.empty()) return;
  for (size_t i = stack_.size(); i-- > 1;) {
    Screen* s = stack_[i - 1].get();
    if (s->seriesPage() == ep.seriesId) {
      backTo(s);
      s->focusEpisode(ep.seasonId, ep.id);
      return;
    }
  }
  // The episode carries enough of the show to start its page.
  media::Item show;
  show.id = ep.seriesId;
  show.kind = media::ItemKind::Series;
  show.name = ep.seriesName;
  show.primary = ep.seriesPrimary;
  show.backdrop = ep.backdrop;
  show.logo = ep.logo;
  show.libraryId = ep.libraryId;
  push(makeShowScreen(*this, show, ep.seasonId, ep.id));
}

void Browser::playbackEnded(const media::Item& item) {
  if (Screen* t = top()) t->played(item);
}

void Browser::openLibrary(const media::Item& lib) { push(makeLibraryScreen(*this, lib)); }
void Browser::openPerson(const media::Person& p, const media::ImageRef& backdrop) {
  push(makePersonScreen(*this, p, backdrop));
}
void Browser::openSearch() { push(makeSearchScreen(*this)); }
void Browser::openDownloads(const media::Item* show) { push(makeDownloadsScreen(*this, show)); }
void Browser::openRequests() { push(makeRequestsScreen(*this)); }
void Browser::openLinkSeerr() { push(makeLinkSeerrScreen(*this)); }
void Browser::openMediaUrl() { push(makeMediaUrlScreen(*this)); }

void Browser::openServer() { push(makeServerScreen(*this)); }
void Browser::openSettings() { push(makeSettingsScreen(*this)); }
void Browser::openLicences() { push(makeLicencesScreen(*this)); }
#if MATINEE_YOUTUBE
void Browser::openYoutube() { push(makeYoutubeScreen(*this)); }
void Browser::openYoutubeSearch() { push(makeYoutubeSearchScreen(*this)); }
void Browser::openVideo(const media::Item& v) { push(makeYoutubeVideoScreen(*this, v)); }
void Browser::openChannel(const media::Item& c) { push(makeYoutubeChannelScreen(*this, c)); }
void Browser::openComments(const media::Item& v, const media::YtCommentsInfo& info) {
  push(makeYoutubeCommentsScreen(*this, v, info));
}
void Browser::openYoutubeSignIn() { push(makeYoutubeSignInScreen(*this)); }
void Browser::openYoutubeLink() { push(makeYoutubeLinkScreen(*this)); }
void Browser::openFeed(media::YtFeedKind kind) { push(makeYoutubeFeedScreen(*this, kind)); }
void Browser::openPlaylist(const media::Item& p) { push(makeYoutubePlaylistScreen(*this, p)); }
#endif

Node* Browser::focusRoot() const {
  Screen* t = top();
  return t ? t->focusRoot() : nullptr;
}

Node* Browser::defaultFocus() {
  Screen* t = top();
  return t ? t->initialFocus() : nullptr;
}

void Browser::restoreFocus() {
  Screen* t = top();
  if (!t) return;
  Node* f = t->savedFocus && t->savedFocus->shown() ? t->savedFocus : t->initialFocus();
  if (f) focus_->setFocus(f);
}

void Browser::setBlackout(float target, bool snap) {
  if (snap)
    blackout_.snap(target);
  else
    blackout_.set(target);
  panel.root.invalidate();
}

void Browser::setLoading(bool on) {
  if (on == loading_) return;
  loading_ = on;
  panel.root.invalidate();
}

void Browser::text(const std::string& s) {
  if (Screen* t = top()) t->text(s);
}

void Browser::erase() {
  if (Screen* t = top()) t->erase();
}

bool Browser::update(float dt, FontSystem& fonts) {
  bool moving = false;
  if (transition_.step(dt)) moving = true;
  float k = ease::outCubic(transition_.running() ? transition_.value() : 1.f);
  Screen* t = top();
  auto* tr = t ? static_cast<ScreenRoot*>(t->root()) : nullptr;
  // Forward: the covered page fades out, or the replaced one.
  Screen* other = forward_ ? (covered_ ? covered_ : leaving_.get()) : leaving_.get();
  auto* orr = other ? static_cast<ScreenRoot*>(other->root()) : nullptr;
  if (tr) {
    tr->setVisible(true);
    tr->opacity = k;
    tr->offsetX = (forward_ ? 48.f : -48.f) * (1 - k);
  }
  if (orr) {
    orr->opacity = 1 - k;
    orr->offsetX = (forward_ ? -48.f : 48.f) * k;
  }
  if (!transition_.running()) {
    if (leaving_) leaving_.reset();
    if (covered_) {
      covered_->root()->setVisible(false);
      covered_ = nullptr;
    }
  }
  if (moving) panel.root.invalidate();
  // Hide screens under the top one.
  for (size_t i = 0; i + 1 < stack_.size(); ++i)
    if (stack_[i].get() != covered_) stack_[i]->root()->setVisible(false);

  if (t) {
    media::Repository* repo = host_->repo();
    if (repo && t->built && t->dataVersion != repo->userDataVersion()) {
      bool first = t->dataVersion == 0;
      t->dataVersion = repo->userDataVersion();
      if (!first) t->refresh();
    }
    t->update(dt);
  }
  if (blackout_.step(dt)) {
    moving = true;
    panel.root.invalidate();
  }
  if (loading_) {
    spin_ += dt;
    panel.root.invalidate();
    moving = true;
  }
  moving |= panel.update(dt, fonts) && panel.animating();
  // Keep focus somewhere on the page.
  if (t && (!focus_->focused() || !focus_->reachable(focus_->focused()))) {
    if (Node* f = t->initialFocus(); f && f->shown()) focus_->setFocus(f);
  }
  return moving;
}

// ---------------------------------------------------------------- look

int look::bucketWidth(float px) {
  static const int widths[] = {120, 160, 240, 320, 400, 480, 640, 800, 960, 1280, 1920};
  for (int w : widths)
    if (w >= px) return w;
  return 1920;
}

// ---------------------------------------------------------------- ActionButton

ActionButton::ActionButton(Icon icon, std::string label, Kind kind)
    : icon_(icon), label_(std::move(label)), kind_(kind) {
  focusable = true;
}

void ActionButton::setLabel(const std::string& l) {
  if (l == label_) return;
  label_ = l;
  shapedValid_ = false;
  invalidateLayout();
}

Vec2 ActionButton::measureContent(FontSystem& fonts) {
  bool small = kind_ == Kind::Pill || kind_ == Kind::Tab || kind_ == Kind::Choice;
  int px = small ? look::kMeta : look::kBody;
  if (!shapedValid_) {
    shaped_ = fonts.shape(label_, px, kind_ == Kind::Primary || kind_ == Kind::Tab ? FontWeight::SemiBold : FontWeight::Medium);
    shapedValid_ = true;
  }
  float h = small ? 60 : 76;
  float iconW = icon_ != Icon::None ? 32 : 0;
  float textW = label_.empty() ? 0 : shaped_.width;
  float padX = label_.empty() ? (h - iconW) * 0.5f : (small ? 28 : 38);
  float w = padX * 2 + iconW + textW + (iconW > 0 && textW > 0 ? 14 : 0);
  return {std::ceil(std::max(w, h)), h};
}

void ActionButton::drawSelf(Painter& p) {
  // Disabled: the same button, faded.
  if (!enabled) p.pushOpacity(0.4f);
  drawButton(p);
  if (!enabled) p.popOpacity();
}

void ActionButton::drawButton(Painter& p) {
  const Theme& th = theme();
  Look k = lookOf(*this);
  bool tab = kind_ == Kind::Tab;
  Rect r = liftedRect(frame, k, tab ? 1.03f : th.liftButton);
  float scale = r.h / std::max(1.f, frame.h);
  Vec2 c = r.center();
  bool round = label_.empty();
  float radius = controlRadius(r.h, round);
  bool primary = kind_ == Kind::Primary;
  bool chosen = selected_ && kind_ == Kind::Choice;
  Color disc{0, 0, 0, 0}, onDisc{0, 0, 0, 0};

  // Primary: light with dark text. The rest: a quiet frosted fill that
  // brightens under the ray. Tabs are bare until chosen or pointed at.
  Color fill, fg;
  if (style() != StyleId::Current) {
    ControlKind kind = primary ? ControlKind::Primary : chosen ? ControlKind::Chosen
                     : tab ? ControlKind::Tab : ControlKind::Secondary;
    ControlPaint cp = drawControl(p, r, radius, k, kind, selected_, true);
    fg = cp.fg;
    disc = cp.iconDisc;
    onDisc = cp.iconOnDisc;
  } else if (primary) {
    fill = mix(th.primary, th.primaryHover, k.lift);
    fg = th.textOnPrimary;
  } else if (chosen) {
    fill = mix(th.accent, mix(th.accent, Color::hex(0xFFFFFFFF), 0.2f), k.lift);
    fg = th.textOnAccent;
  } else if (tab) {
    Color rest = selected_ ? th.controlHover : th.control.withAlpha(0);
    fill = mix(rest, selected_ ? Color::hex(0xFFFFFF47) : th.control, k.lift);
    fg = mix(selected_ ? th.text : th.textDim, th.text, k.lift);
  } else {
    fill = mix(th.control, th.controlHover, k.lift);
    fg = th.text;
  }
  if (style() == StyleId::Current) {
    if (!tab) drawElevation(p, r, radius, k.lift, primary);
    if (fill.a > 0.002f) p.rect(r, radius, fill);
    if (!tab) drawSheen(p, r, radius, k.lift);
    drawFlash(p, r, radius, k.press);
    drawFocusRing(p, r, radius, k.focus);
  }

  bool hasText = !label_.empty();
  float iconW = icon_ != Icon::None ? 32 * scale : 0;
  float contentW = iconW + (hasText ? shaped_.width + (iconW > 0 ? 14 * scale : 0) : 0);
  float x = c.x - contentW * 0.5f;
  if (ring_ >= 0 && icon_ != Icon::None) {
    // Download progress around the icon: a faint track and an arc from the
    // top, clockwise.
    Vec2 ic{x + iconW * 0.5f, c.y};
    float rr = 18 * scale, kk = clampf(ring_, 0, 1);
    p.arc(ic, rr, 3.4f * scale, 0, kPi, fg.withAlpha(0.3f));
    if (kk > 0.004f) p.arc(ic, rr, 3.4f * scale, -kPi * 0.5f + kk * kPi, std::max(kk * kPi, 0.12f), primary ? fg : th.accent);
    drawIcon(p, icon_, ic, 20 * scale, fg);
  } else if (icon_ != Icon::None) {
    if (disc.a > 0) {
      // The main action's icon in a disc of the accent.
      p.circle({x + iconW * 0.5f, c.y}, 22 * scale, disc);
      drawIcon(p, icon_, {x + iconW * 0.5f, c.y}, 22 * scale, onDisc);
    } else {
      drawIcon(p, icon_, {x + iconW * 0.5f, c.y}, 28 * scale, fg);
    }
  }
  if (hasText) {
    float tx = x + (iconW > 0 ? iconW + 14 * scale : 0);
    float baseline = c.y + (shaped_.ascender + shaped_.descender) * 0.5f;
    p.text(shaped_, {std::round(tx), std::round(baseline)}, fg);
  }
  if (progress_ >= 0) {
    Rect bar{r.x + radius, r.bottom() - 13 * scale, r.w - 2 * radius, 5 * scale};
    bool dark = primary && fg.r + fg.g + fg.b < 1.5f;
    p.rect(bar, 2.5f * scale, dark ? Color::hex(0x0000002E) : Color::hex(0xFFFFFF40));
    p.rect({bar.x, bar.y, std::max(bar.h, bar.w * clampf(progress_, 0, 1)), bar.h}, 2.5f * scale,
           dark ? fg : primary ? Color::hex(0xFFFFFFFF) : th.accent);
  }
}

// ---------------------------------------------------------------- Popup

Popup::Popup(const std::string& title, const std::vector<std::string>& options, int selected,
             std::function<void(int)> onPick, const std::vector<std::string>& details) {
  const Theme& th = theme();
  popup = true;
  radius = th.radiusPanel - 6;
  shadowBlur = 40;
  axis = Axis::Column;
  padding = Insets{14, 20, 14, 14};
  gap = 6;
  align = Align::Stretch;
  width = 580;
  auto* header = add<Label>(title, look::kMeta, FontWeight::SemiBold);
  header->color = th.textDim;
  header->padding = Insets{18, 4, 18, 6};
  auto* list = add<ScrollList>();
  list->align = Align::Stretch;
  list->maxHeight = 640;
  for (int i = 0; i < int(options.size()); ++i) {
    auto* item = list->add<ListItem>(options[i], i < int(details.size()) ? details[i] : "", i == selected);
    item->onActivate = [onPick, i] { onPick(i); };
    if (i == selected || !selectedNode_) selectedNode_ = item;
  }
}

// ---------------------------------------------------------------- spinner

void drawSpinner(Painter& p, Vec2 c, float r, float phase, Color col) {
  p.arc(c, r, 5, 0, kPi, col.withAlpha(0.15f));
  p.arc(c, r, 5, -phase * 4.2f, 1.1f + 0.5f * std::sin(phase * 2.3f), col);
}

}  // namespace mt::browse
