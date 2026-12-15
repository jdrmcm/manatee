#include "app/player_ui.h"

#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

#include "ui/text.h"

namespace mt {

using namespace ui;

namespace {

std::string languageName(const std::string& code) {
  static const std::map<std::string, std::string> names = {
      {"eng", "English"}, {"en", "English"}, {"jpn", "Japanese"}, {"ja", "Japanese"},
      {"ger", "German"}, {"deu", "German"}, {"de", "German"}, {"fre", "French"}, {"fra", "French"},
      {"fr", "French"}, {"spa", "Spanish"}, {"es", "Spanish"}, {"ita", "Italian"}, {"it", "Italian"},
      {"por", "Portuguese"}, {"pt", "Portuguese"}, {"rus", "Russian"}, {"ru", "Russian"},
      {"chi", "Chinese"}, {"zho", "Chinese"}, {"zh", "Chinese"}, {"kor", "Korean"}, {"ko", "Korean"},
      {"dut", "Dutch"}, {"nld", "Dutch"}, {"nl", "Dutch"}, {"swe", "Swedish"}, {"sv", "Swedish"},
      {"nor", "Norwegian"}, {"dan", "Danish"}, {"fin", "Finnish"}, {"pol", "Polish"},
      {"tur", "Turkish"}, {"ara", "Arabic"}, {"hin", "Hindi"}, {"und", ""}};
  auto it = names.find(code);
  return it != names.end() ? it->second : code;
}

// One environment in the picker: its picture (black for Void) with the
// name under it. The ray lifts it; the current one carries an accent
// check and ring.
class EnvCard : public Node {
 public:
  static constexpr float kW = 200, kH = 100;
  EnvCard(std::string name, const media::ImageRequest& thumb, bool selected) : selected(selected), name_(std::move(name)) {
    focusable = true;
    slot_.set(thumb);
    width = kW;
    height = kH + 44;
  }
  bool selected;
  bool animateSelf(float dt) override {
    bool redraw = false;
    bool more = slot_.step(redraw);
    if (redraw) invalidate();
    return more;
  }
  void drawSelf(Painter& p) override {
    const Theme& th = theme();
    if (!shaped_) {
      TextLayout t = layoutText(p.fonts(), name_, th.textBody, FontWeight::SemiBold, kW, 1);
      if (!t.lines.empty()) text_ = t.lines[0];
      shaped_ = true;
    }
    Look k = lookOf(*this);
    Rect base{frame.x, frame.y, kW, kH};
    Rect img = liftedRect(base, k, th.liftCard);
    float radius = th.radiusItem * img.w / kW;
    drawCardUnder(p, img, radius, k);
    p.rect(img, radius, Color::hex(0x050608FF));
    if (slot_.req.valid()) slot_.draw(p, img, radius, Color{1, 1, 1, 1});
    else p.rect(img, radius, Color::hex(0x15171CFF), Color::hex(0x030304FF));
    drawCardOver(p, img, radius, k);
    if (selected) {
      p.stroke(img.inset(-3), radius + 3, 3, th.accent);
      Vec2 bc{img.right() - 20, img.y + 20};
      p.circle(bc, 14, th.accent);
      drawIcon(p, Icon::Check, bc, 18, th.textOnAccent);
    }
    drawFocusRing(p, selected ? img.inset(-3) : img, radius, k.focus);
    float baseline = base.bottom() + 12 + text_.ascender + 4 * k.lift;
    p.text(text_, {std::round(base.center().x - text_.width * 0.5f), std::round(baseline)},
           selected ? th.text : mix(th.textDim, th.text, k.lift));
  }

 private:
  std::string name_;
  ShapedText text_;
  bool shaped_ = false;
  ImageSlot slot_;
};

// An icon in a round well, as on a tile (not pressable).
class IconWell : public Node {
 public:
  explicit IconWell(Icon icon) : icon_(icon) { width = height = 2 * Tile::kWell; }
  void drawSelf(Painter& p) override {
    p.circle(frame.center(), Tile::kWell, theme().well);
    drawIcon(p, icon_, frame.center(), 24, theme().text);
  }

 private:
  Icon icon_;
};

std::string channelName(int ch) {
  switch (ch) {
    case 0: return "";
    case 1: return "Mono";
    case 2: return "Stereo";
    case 6: return "5.1";
    case 8: return "7.1";
    default: return std::to_string(ch) + " ch";
  }
}

std::string codecName(const std::string& c) {
  static const std::map<std::string, std::string> names = {
      {"subrip", "SRT"}, {"ass", "ASS"}, {"ssa", "SSA"}, {"hdmv_pgs_subtitle", "PGS"},
      {"dvd_subtitle", "VobSub"}, {"mov_text", "Text"}, {"webvtt", "VTT"}, {"aac", "AAC"},
      {"ac3", "Dolby Digital"}, {"eac3", "Dolby Digital+"}, {"truehd", "TrueHD"}, {"dts", "DTS"},
      {"flac", "FLAC"}, {"opus", "Opus"}, {"vorbis", "Vorbis"}, {"mp3", "MP3"}, {"pcm_s16le", "PCM"},
      {"pcm_s24le", "PCM"}};
  auto it = names.find(c);
  if (it != names.end()) return it->second;
  std::string u = c;
  for (char& ch : u) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  return u;
}

void trackText(const Track& t, int index, std::string& title, std::string& detail) {
  std::string lang = languageName(t.lang);
  title = !t.title.empty() ? t.title : !lang.empty() ? lang : "Track " + std::to_string(index);
  std::vector<std::string> parts;
  if (!t.title.empty() && !lang.empty()) parts.push_back(lang);
  if (!t.codec.empty()) parts.push_back(codecName(t.codec));
  if (t.type == "audio" && t.channels) parts.push_back(channelName(t.channels));
  if (t.external) parts.push_back("External");
  detail.clear();
  for (size_t i = 0; i < parts.size(); ++i) detail += (i ? "  \xC2\xB7  " : "") + parts[i];
}

// What Auto finds for this file, and where it says so.
std::string foundText(const ResolvedLayout& r) {
  const char* from = r.source == LayoutSource::File ? " (marked in the file)"
                     : r.source == LayoutSource::Name ? " (from the name)" : "";
  return layoutTitle(r.layout) + from;
}

// Panel textures keep a margin so shadows have room.
constexpr float kMargin = 20;
// Subtitles over a 180 or 360 degree video, at 100%: 1.4 degrees.
constexpr float kSubtitlePx = 44;

}  // namespace

// Thin bar that fills during the autoplay countdown.
class PlayerUI::Countdown : public Node {
 public:
  float fraction = -1;
  Vec2 measureContent(FontSystem&) override { return {10, 6}; }
  void drawSelf(Painter& p) override {
    if (fraction < 0) return;
    p.rect(frame, 3, Color::hex(0xFFFFFF26));
    p.rect({frame.x, frame.y, std::max(frame.h, frame.w * clampf(fraction, 0, 1)), frame.h}, 3, theme().accent);
  }
};

PlayerUI::PlayerUI(PlayerActions actions) : act_(std::move(actions)) {
  buildControls();
  buildQuickBar();
  buildUpNext();
  buildDock();
  picker.root.visible = false;
}

void PlayerUI::buildUpNext() {
  const Theme& th = theme();
  Node& root = upNext.root;
  root.padding = Insets::all(kMargin);
  // The card sits at the bottom of the texture at its content's height: the
  // texture has room for a detail of two lines, and the placement in the app
  // counts from the bottom edge.
  root.align = Align::End;
  root.justify = Align::End;
  upNextBox_ = root.add<Box>();
  upNextBox_->width = float(upNext.width) - 2 * kMargin;
  upNextBox_->frosted = true;
  upNextBox_->radius = th.radiusPanel - 8;
  upNextBox_->shadowBlur = 24;
  upNextBox_->axis = Axis::Row;
  upNextBox_->padding = Insets::all(th.space4);
  upNextBox_->gap = 20;
  upNextBox_->align = Align::Center;
  upNextImage_ = upNextBox_->add<Image>();
  upNextImage_->width = 256;
  upNextImage_->height = 144;
  upNextImage_->radius = th.radiusItem;
  upNextImage_->placeholder = th.placeholder;
  Node* col = upNextBox_->add<Node>();
  col->axis = Axis::Column;
  col->gap = 6;
  col->grow = 1;
  col->align = Align::Stretch;
  auto* heading = col->add<Label>("Up Next", th.textSmall, FontWeight::SemiBold);
  heading->accentColor = true;
  upNextTitle_ = col->add<Label>("", th.textBody, FontWeight::SemiBold);
  upNextTitle_->setWrap(340, 1);
  upNextDetail_ = col->add<Label>("", th.textSmall);
  upNextDetail_->setWrap(340, 2);
  upNextDetail_->color = th.textDim;
  Node* buttons = col->add<Node>();
  buttons->axis = Axis::Row;
  buttons->gap = th.space3;
  buttons->align = Align::Center;
  buttons->padding = Insets{0, 8, 0, 0};
  upNextPlay_ = buttons->add<Button>(Icon::Play, "Play", Button::Style::Pill);
  upNextPlay_->iconSize = 22;
  upNextPlay_->primary = true;  // the main action
  upNextPlay_->onActivate = [this] { if (act_.playNext) act_.playNext(); };
  auto* close = buttons->add<Button>(Icon::Close);
  close->iconSize = 24;
  close->onActivate = [this] { if (act_.dismissUpNext) act_.dismissUpNext(); };
  countdown_ = col->add<Countdown>();
  countdown_->padding = Insets{0, 6, 0, 0};
  upNext.root.visible = false;
}

void PlayerUI::setCommentsAvailable(bool on) { comments_->setVisible(on); }

void PlayerUI::setCommentsOpen(bool on) { comments_->setSelected(on); }

void PlayerUI::setLive(bool on, const std::string& label) {
  live_ = on;
  scrub_->setVisible(!on);
  skipBack_->setVisible(!on);
  skipFwd_->setVisible(!on);
  audio_->setVisible(!on);
  subs_->setVisible(!on);
  layoutButton_->setVisible(!on);
  chapter_->setVisible(false);
  remaining_->setVisible(!on);
  // Without the bar the box is shorter: the label and the one button.
  controlsBox_->height = on ? 128 : kControlsH - 2 * kMargin;
  controlsBox_->invalidateLayout();
  if (on) {
    time_->setText(label);
    play_->setIcon(Icon::Close);
  }
  // Down from the transport still reaches the quick bar.
  scrub_->navNext[int(Dir::Down)] = play_;
}

void PlayerUI::setUpNext(const std::string& title, const std::string& detail, const media::ImageRequest& image) {
  upNextTitle_->setText(title);
  upNextDetail_->setText(detail);
  upNextImage_->setRequest(image);
}

void PlayerUI::setUpNextCountdown(float f) {
  if (f == countdown_->fraction) return;
  countdown_->fraction = f;
  countdown_->invalidate();
}

void PlayerUI::buildControls() {
  const Theme& th = theme();
  Node& root = controls.root;
  root.padding = Insets::all(kMargin);
  root.align = Align::Stretch;
  // The box sits at the bottom; the room above is for scrub previews.
  root.axis = Axis::Column;
  root.justify = Align::End;
  controlsBox_ = root.add<Box>();
  controlsBox_->height = kControlsH - 2 * kMargin;
  controlsBox_->frosted = true;
  controlsBox_->radius = th.radiusPanel - 8;
  controlsBox_->shadowBlur = 24;
  controlsBox_->axis = Axis::Column;
  controlsBox_->padding = Insets{24, 2, 24, 10};
  controlsBox_->align = Align::Stretch;

  // The bar, with the time gone and the time left under its ends and the
  // chapter between them.
  scrub_ = controlsBox_->add<ScrubBar>();
  scrub_->height = 42;
  scrub_->onSeek = [this](double t, bool final) { if (act_.seek) act_.seek(t, final); };
  Node* times = controlsBox_->add<Node>();
  times->axis = Axis::Row;
  times->align = Align::Center;
  times->padding = Insets{6, 0, 6, 0};
  time_ = times->add<Label>("0:00", th.textSmall, FontWeight::SemiBold);
  time_->color = th.textDim;
  time_->width = 150;
  chapter_ = times->add<Label>("", th.textSmall, FontWeight::Medium);
  chapter_->color = th.textDim;
  chapter_->grow = 1;
  chapter_->textAlign = Align::Center;
  chapter_->setWrap(380, 1);
  chapter_->visible = false;
  times->add<Node>()->grow = 1;
  remaining_ = times->add<Label>("", th.textSmall, FontWeight::SemiBold);
  remaining_->color = th.textDim;
  remaining_->width = 150;
  remaining_->textAlign = Align::End;

  Node* row = controlsBox_->add<Node>();
  row->axis = Axis::Row;
  row->align = Align::Center;
  row->grow = 1;

  // Tracks on the left, the transport in the middle (Play largest), the
  // 3D layout and the comments on the right; the side groups have the same width so the
  // transport sits in the middle.
  constexpr float kSide = 130, kSmall = 56;
  Node* left = row->add<Node>();
  left->axis = Axis::Row;
  left->width = kSide;
  left->align = Align::Center;
  left->gap = th.space1;
  audio_ = left->add<Button>(Icon::Audio);
  audio_->quiet = true;
  audio_->width = audio_->height = kSmall;
  audio_->iconSize = 28;
  subs_ = left->add<Button>(Icon::Subtitles);
  subs_->quiet = true;
  subs_->width = subs_->height = kSmall;
  subs_->iconSize = 28;

  row->add<Node>()->grow = 1;
  Node* mid = row->add<Node>();
  mid->axis = Axis::Row;
  mid->gap = th.space4;
  mid->align = Align::Center;
  auto* back = skipBack_ = mid->add<Button>(Icon::SkipBack);
  back->quiet = true;
  back->iconSize = 30;
  back->width = back->height = 60;
  back->onActivate = [this] { if (act_.skip) act_.skip(-10); };
  play_ = mid->add<Button>(Icon::Pause);
  play_->primary = true;
  play_->width = play_->height = 74;
  play_->iconSize = 32;
  play_->onActivate = [this] { if (act_.togglePause) act_.togglePause(); };
  auto* fwd = skipFwd_ = mid->add<Button>(Icon::SkipForward);
  fwd->quiet = true;
  fwd->iconSize = 30;
  fwd->width = fwd->height = 60;
  fwd->onActivate = [this] { if (act_.skip) act_.skip(10); };
  row->add<Node>()->grow = 1;

  Node* right = row->add<Node>();
  right->axis = Axis::Row;
  right->width = kSide;
  right->justify = Align::End;
  right->align = Align::Center;
  right->gap = th.space1;
  layoutButton_ = right->add<Button>(Icon::Goggles);
  layoutButton_->quiet = true;
  layoutButton_->width = layoutButton_->height = kSmall;
  layoutButton_->iconSize = 28;
  // YouTube videos only: the comments beside the screen.
  comments_ = right->add<Button>(Icon::Comment);
  comments_->quiet = true;
  comments_->width = comments_->height = kSmall;
  comments_->iconSize = 28;
  comments_->visible = false;
  // Down from the bar lands on Play, not the track buttons.
  scrub_->navNext[int(Dir::Down)] = play_;
}

void PlayerUI::buildQuickBar() {
  const Theme& th = theme();
  Node& root = quickBar.root;
  root.padding = Insets::all(kMargin);
  root.justify = Align::Start;  // hangs from the top, under the screen
  root.align = Align::Center;
  quickBox_ = root.add<Box>();
  quickBox_->frosted = true;
  quickBox_->radius = th.radiusPanel - 8;
  quickBox_->shadowBlur = 24;
  quickBox_->axis = Axis::Column;
  quickBox_->align = Align::Start;
  quickBox_->padding = Insets{14, 6, 14, 14};
  quickBox_->gap = th.space2;

  // Two groups of four tiles, two by two: compact, like a remote.
  constexpr float kTileW = 320;
  auto caption = [&](const char* text) {
    auto* l = quickBox_->add<Label>(text, th.textSmall, FontWeight::SemiBold);
    l->color = th.textDim;
    l->setRole(TextRole::Caption);
    l->padding = Insets{8, 6, 0, 0};
  };
  auto row = [&] {
    Node* r = quickBox_->add<Node>();
    r->axis = Axis::Row;
    r->gap = th.space2 + 2;
    r->align = Align::Center;
    return r;
  };
  auto tile = [&](Node* r, Icon icon, const char* title, std::function<void()> f) {
    auto* t = r->add<Tile>(icon, title, "");
    t->width = kTileW;
    t->onActivate = std::move(f);
    return t;
  };

  // What is around the screen: the environment (its picker), passthrough,
  // and how bright it all is.
  caption("View");
  Node* view = row();
  env_ = tile(view, Icon::Landscape, "Environment", [this] { if (act_.openEnvironments) act_.openEnvironments(); });
  env_->chevron = true;
  passthrough_ = tile(view, Icon::Window, "Passthrough", [this] { if (act_.togglePassthrough) act_.togglePassthrough(); });
  // A tile that holds its own minus and plus at its right end. The words
  // take what room the buttons leave and cut with an ellipsis if they
  // must, so the buttons always stay inside the tile.
  struct Stepper {
    Box* tile;
    Label* value;
    Button *less, *more;
  };
  auto stepper = [&](Node* r, Icon icon, const char* title, float w, std::function<void(int)> step) {
    constexpr float kPadL = 12, kPadR = 10, kButton = 48, kWordsPad = 4;
    const float gap = th.space2;
    Stepper st;
    st.tile = r->add<Box>();
    st.tile->tile = true;
    st.tile->radius = th.radiusCard;
    st.tile->axis = Axis::Row;
    st.tile->align = Align::Center;
    st.tile->width = w;
    st.tile->height = Tile::kHeight;
    st.tile->padding = Insets{kPadL, 0, kPadR, 0};
    st.tile->gap = gap;
    st.tile->add<IconWell>(icon);
    Node* words = st.tile->add<Node>();
    words->axis = Axis::Column;
    words->padding = Insets{kWordsPad, 0, 0, 0};
    words->width = 0;  // measures as nothing: it gets the spare room
    words->grow = 1;
    float room = w - kPadL - kPadR - 2 * Tile::kWell - 2 * kButton - 3 * gap - kWordsPad;
    auto* name = words->add<Label>(title, th.textBody, FontWeight::SemiBold);
    name->setWrap(room, 1);
    st.value = words->add<Label>("", th.textSmall, FontWeight::Medium);
    st.value->color = th.textDim;
    st.value->setWrap(room, 1);
    st.less = st.tile->add<Button>(Icon::Minus);
    st.more = st.tile->add<Button>(Icon::Plus);
    for (Button* b : {st.less, st.more}) {
      b->width = b->height = kButton;
      b->iconSize = 22;
    }
    st.less->onActivate = [step] { step(-1); };
    st.more->onActivate = [step] { step(1); };
    return st;
  };
  // Overlay mode: the background dim, black behind the screen, in steps, in
  // place of the environment and passthrough. It takes the whole row.
  Stepper dim = stepper(view, Icon::Landscape, "Background dim", 2 * kTileW + view->gap,
                        [this](int d) { if (act_.backgroundDim) act_.backgroundDim(d); });
  dimTile_ = dim.tile;
  dimTile_->visible = false;
  dimValue_ = dim.value;
  dimValue_->setText("Off");
  dimLess_ = dim.less;
  dimMore_ = dim.more;
  Node* view2 = row();
  Stepper light = stepper(view2, Icon::Sun, "Brightness", kTileW,
                          [this](int d) { if (act_.brightness) act_.brightness(d); });
  level_ = light.value;
  level_->setText("100%");
  dimmer_ = light.less;
  brighter_ = light.more;
  night_ = tile(view2, Icon::Moon, "Night", [this] { if (act_.toggleNight) act_.toggleNight(); });

  // The screen: curve, placement, plane mode, and back to the default.
  // Size, distance and turn come from grabbing the screen and its corners.
  caption("Screen");
  Node* screen = row();
  curve_ = tile(screen, Icon::Flat, "Shape", [this] { if (act_.toggleCurve) act_.toggleCurve(); });
  // Follow, Lock or Pinned: one tile that steps through them.
  follow_ = tile(screen, Icon::Follow, "Placement", [this] { if (act_.togglePlacement) act_.togglePlacement(); });
  Node* screen2 = row();
  plane_ = tile(screen2, Icon::Plane, "Plane mode", [this] { if (act_.togglePlane) act_.togglePlane(); });
  // Last, in the far corner from where focus lands.
  reset_ = tile(screen2, Icon::Restart, "Reset screen", [this] { if (act_.resetScreen) act_.resetScreen(); });
  reset_->setValue("Size and place");
}


void PlayerUI::setResetUndo(bool on) {
  reset_->setTitle(on ? "Undo reset" : "Reset screen");
  reset_->setValue(on ? "Put it back" : "Size and place");
}

void PlayerUI::buildDock() {
  const Theme& th = theme();
  Node& root = dock.root;
  root.padding = Insets::all(kMargin);
  root.justify = Align::Center;
  root.align = Align::Center;
  dockBox_ = root.add<Box>();
  dockBox_->frosted = true;
  dockBox_->radius = 42;
  dockBox_->shadowBlur = 16;
  dockBox_->axis = Axis::Row;
  dockBox_->align = Align::Center;
  dockBox_->padding = Insets::all(th.space2);
  dockBox_->gap = th.space2;
  auto* back = dockBox_->add<Button>(Icon::Back);
  back->onActivate = [this] { if (act_.back) act_.back(); };
  auto* menu = dockBox_->add<Button>(Icon::Menu);
  menu->onActivate = [this] { if (act_.menu) act_.menu(); };

  // Overlay mode has no system menu of its own to quit from: a red Quit
  // under the lower right corner, across from the dock. The box keeps to
  // the right of its panel.
  Node& qr = quit.root;
  qr.padding = Insets::all(kMargin);
  qr.justify = Align::End;
  qr.align = Align::Center;
  quitBox_ = qr.add<Box>();
  quitBox_->frosted = true;
  quitBox_->radius = 42;
  quitBox_->shadowBlur = 16;
  quitBox_->axis = Axis::Row;
  quitBox_->align = Align::Center;
  quitBox_->padding = Insets::all(th.space2);
  quitButton_ = quitBox_->add<Button>(Icon::Power, "Quit", Button::Style::Pill);
  quitButton_->danger = true;
  quitButton_->iconSize = 26;
  quitButton_->holdSeconds = kQuitHoldS;
  quitButton_->onHold = [this] { if (act_.quit) act_.quit(); };

  // Tracking badge: position tracking is unreliable; select for plane mode.
  Node& b = badge.root;
  b.padding = Insets::all(kMargin);
  b.justify = Align::Center;
  b.align = Align::Center;
  auto* box = b.add<Box>();
  box->fill = th.panel;
  box->border = th.accent.withAlpha(0.55f);
  badgeBox_ = box;
  box->radius = 42;
  box->shadowBlur = 16;
  box->padding = Insets::all(th.space2);
  badgeButton_ = box->add<Button>(Icon::Plane);
  // Larger than the other round buttons: it has to be seen at a glance.
  badgeButton_->width = badgeButton_->height = 84;
  badgeButton_->iconSize = 42;
  badgeButton_->setSelected(true);
  badgeButton_->onActivate = [this] { if (act_.togglePlane) act_.togglePlane(); };

  Node& n = notice.root;
  n.padding = Insets::all(kMargin);
  n.justify = Align::Center;
  n.align = Align::Center;
  noticeBox_ = n.add<Box>();
  noticeBox_->frosted = true;
  noticeBox_->radius = 42;
  noticeBox_->shadowBlur = 16;
  noticeBox_->padding = Insets{th.space6 + 8, th.space4 + 2, th.space6 + 8, th.space4 + 2};
  noticeText_ = noticeBox_->add<Label>("", th.textTitle, FontWeight::SemiBold);

  // Subtitles for a video with no screen to draw them on: the text on a
  // dark plate, growing up from the panel's bottom edge.
  Node& st = subtitles.root;
  st.padding = Insets::all(kMargin);
  st.justify = Align::Center;
  st.align = Align::End;
  st.visible = false;
  subtitleBox_ = st.add<Box>();
  subtitleBox_->fill = Color{0, 0, 0, 0.6f};
  subtitleBox_->radius = th.radiusItem;
  subtitleBox_->padding = Insets{28, 10, 28, 14};
  subtitleText_ = subtitleBox_->add<Label>("", int(kSubtitlePx), FontWeight::Medium);
  subtitleText_->textAlign = Align::Center;
  subtitleText_->lineSpacing = 1.25f;
}

void PlayerUI::setNotice(const std::string& text) { noticeText_->setText(text); }

void PlayerUI::setSubtitle(const std::string& text, float scale) {
  int px = int(std::lround(kSubtitlePx * clampf(scale, 0.5f, 2.f)));
  subtitleText_->setSize(px);
  // As many lines as the panel holds.
  float room = float(subtitles.height) - 2 * kMargin - 24;
  subtitleText_->setWrap(float(subtitles.width) - 2 * kMargin - 56,
                         std::max(1, int(room / (float(px) * subtitleText_->lineSpacing))));
  subtitleText_->setText(text);
  subtitles.root.setVisible(!text.empty());
}

void PlayerUI::themeChanged() { badgeBox_->border = theme().accent.withAlpha(0.55f); }

double upNextLead(const std::vector<Chapter>& chapters, double duration, double fallback) {
  if (!(duration > 0)) return fallback;
  for (const Chapter& c : chapters) {
    std::string t;
    for (char ch : c.title) t += char(std::tolower(static_cast<unsigned char>(ch)));
    bool credits = t.find("credit") != std::string::npos || t == "ed" || t == "ending" || t == "outro" ||
                   t.find("end titles") != std::string::npos || t.find("closing") != std::string::npos;
    // Only near the end: an opening "credits" chapter is not the end.
    if (credits && c.time >= duration * 0.7 && duration - c.time >= 5) return duration - c.time;
  }
  return fallback;
}

void PlayerUI::sync(const PlayerState& s, bool curved, const ViewState& v) {
  // A live picture has no time, chapters or pause.
  if (!live_) {
    scrub_->setTimes(s.position, s.duration, s.cachedUntil);
    if (s.chapters.size() != chapterCount_) {
      std::vector<double> marks;
      for (auto& c : s.chapters) marks.push_back(c.time);
      scrub_->setChapters(marks);
      chapterCount_ = s.chapters.size();
    }
    double shown = scrub_->displayPosition();
    time_->setText(formatTime(shown));
    remaining_->setText("\xE2\x88\x92" + formatTime(std::max(0.0, s.duration - shown)));
    std::string chap;
    for (auto& c : s.chapters)
      if (c.time <= shown + 0.25) chap = c.title;
    // Some files name chapters by their start time; that says nothing new.
    if (chap.size() >= 5 && std::isdigit(static_cast<unsigned char>(chap[0])) && chap.find(':') != std::string::npos &&
        chap.find_first_not_of("0123456789:.") == std::string::npos)
      chap.clear();
    chapter_->setVisible(!chap.empty());
    chapter_->setText(chap);
    play_->setIcon(s.paused || s.ended ? Icon::Play : Icon::Pause);
  }
  bool hasAudio = false, hasSubs = false;
  for (auto& t : s.tracks) {
    hasAudio |= t.type == "audio";
    hasSubs |= t.type == "sub";
  }
  audio_->enabled = hasAudio;
  subs_->enabled = hasSubs;
  // While a 180 or 360 degree video is all around, the tiles for the
  // screen and for what is behind it wait.
  auto usable = [](Tile* t, bool on) {
    if (t->enabled == on) return;
    t->enabled = on;
    t->invalidate();
  };
  const char* const kAround = "Not for 180/360";
  layout_ = v.layout;
  layoutPicked_ = v.layoutPicked;
  layoutFound_ = v.layoutFound;
  frameAspect_ = float(s.frameAspect);
  layoutButton_->setSelected(!layout_.plain());
  curve_->setIcon(curved ? Icon::Curved : Icon::Flat);
  curve_->setValue(v.sphere ? kAround : curved ? "Curved" : "Flat");
  usable(curve_, !v.sphere);
  usable(follow_, !v.sphere);
  usable(reset_, !v.sphere);
  usable(env_, !v.sphere);
  bool pass = v.passthrough && v.passthroughAvailable;
  passthrough_->setOn(pass);
  passthrough_->setValue(!v.passthroughAvailable ? "Not here" : v.sphere ? kAround : pass ? "On" : "Off");
  usable(passthrough_, v.passthroughAvailable && !v.sphere);
  env_->setValue(v.sphere ? kAround : v.environmentName);
  for (auto& e : envChoices_)
    if (e.name == v.environmentName) env_->setImage(e.thumb);
  char pct[16];
  std::snprintf(pct, sizeof pct, "%d%%", int(std::lround(v.brightness * 100)));
  level_->setText(pct);
  if (dimTile_->visible != v.dimAvailable) {
    dimTile_->setVisible(v.dimAvailable);
    env_->setVisible(!v.dimAvailable);
    passthrough_->setVisible(!v.dimAvailable);
  }
  if (v.dimAvailable) {
    std::snprintf(pct, sizeof pct, "%d%%", int(std::lround(v.backgroundDim * 100)));
    dimValue_->setText(v.backgroundDim <= 0.001f ? "Off" : pct);
  }
  night_->setOn(v.night);
  night_->setValue(v.night ? "On" : "Off");
  plane_->setOn(v.plane);
  plane_->setValue(v.plane ? "On" : "Off");
  // Outside plane mode Follow does nothing: the screen is locked.
  Placement mode = v.placement == Placement::Follow && !v.plane ? Placement::Lock : v.placement;
  follow_->setIcon(mode == Placement::Follow ? Icon::Follow : mode == Placement::Lock ? Icon::Lock : Icon::Pin);
  follow_->setValue(v.sphere                      ? kAround
                    : mode == Placement::Follow ? "Follow"
                    : mode == Placement::Lock   ? "Lock"
                                                : "Pinned");
  if (subScaleValue_) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%d%%", int(s.subScale * 100 + 0.5));
    subScaleValue_->setText(buf);
  }
  if (pickerKind_ == Picker::Layout) syncLayoutPicker();
  if (pickerKind_ == Picker::Audio || pickerKind_ == Picker::Subtitles) {
    // Keep check marks in step with the player.
    for (auto& c : pickerBox_->children) {
      auto* list = dynamic_cast<ScrollList*>(c.get());
      if (!list) continue;
      size_t i = 0;
      std::vector<const Track*> tracks;
      std::string type = pickerKind_ == Picker::Audio ? "audio" : "sub";
      for (auto& t : s.tracks)
        if (t.type == type) tracks.push_back(&t);
      bool anySub = false;
      for (auto* t : tracks) anySub |= t->selected;
      for (auto& item : list->children) {
        auto* li = dynamic_cast<ListItem*>(item.get());
        if (!li) continue;
        bool sel;
        if (pickerKind_ == Picker::Subtitles && i == 0)
          sel = !anySub;
        else {
          size_t ti = pickerKind_ == Picker::Subtitles ? i - 1 : i;
          sel = ti < tracks.size() && tracks[ti]->selected;
        }
        if (sel != li->selected) {
          li->selected = sel;
          li->invalidate();
        }
        ++i;
      }
    }
  }
}

void PlayerUI::syncLayoutPicker() {
  if (!layoutAuto_) return;
  if (layoutAuto_->selected == layoutPicked_) {
    layoutAuto_->selected = !layoutPicked_;
    layoutAuto_->invalidate();
  }
  layoutAuto_->setDetail(foundText(layoutFound_));
  for (int i = 0; i < 3; ++i) {
    layoutKinds_[i]->setSelected(int(layout_.projection) == i);
    layoutEyes_[i]->setSelected(int(layout_.packing) == i);
  }
  layoutHalf_->setOn(layout_.squeezed);
  layoutHalf_->setVisible(layout_.stereo() && !layout_.spherical());
  layoutSwap_->setOn(layout_.swapEyes);
  layoutSwap_->setVisible(layout_.stereo());
}

void PlayerUI::rebuildPicker(const PlayerState& s) {
  const Theme& th = theme();
  Node& root = picker.root;
  root.clearChildren();
  subScaleValue_ = nullptr;
  layoutAuto_ = nullptr;
  layoutHalf_ = layoutSwap_ = nullptr;
  root.padding = Insets::all(kMargin);
  root.align = Align::End;  // sits on the panel's bottom edge, grows upward
  root.justify = Align::End;
  pickerBox_ = root.add<Box>();
  pickerBox_->popup = true;
  pickerBox_->radius = th.radiusPanel - 6;
  pickerBox_->shadowBlur = 32;
  pickerBox_->axis = Axis::Column;
  pickerBox_->padding = Insets{10, 14, 10, 10};
  pickerBox_->gap = th.space1;
  pickerBox_->align = Align::Stretch;
  pickerBox_->width = 480;

  if (pickerKind_ == Picker::Environment) {
    // A grid of pictures, three to a row, centered over the view menu.
    root.align = Align::End;
    root.justify = Align::Center;
    pickerBox_->width = -1;
    pickerBox_->padding = Insets{22, 18, 22, 22};
    pickerBox_->gap = th.space4;
    auto* header = pickerBox_->add<Label>("Environment", th.textTitle, FontWeight::SemiBold);
    header->padding = Insets{4, 0, 0, 0};
    auto* list = pickerBox_->add<ScrollList>();
    list->align = Align::Start;
    list->maxHeight = 3 * EnvCard::kH + 3 * 44 + 2 * 18 + 12;
    list->gap = 18;
    list->padding = Insets{0, 6, 0, 6};  // room for the lift
    Node* line = nullptr;
    for (size_t i = 0; i < envChoices_.size(); ++i) {
      if (i % 3 == 0) {
        line = list->add<Node>();
        line->axis = Axis::Row;
        line->gap = 18;
      }
      auto& e = envChoices_[i];
      auto* item = line->add<EnvCard>(e.name, e.thumb, e.id == envCurrent_);
      std::string id = e.id;
      item->onActivate = [this, id] { if (act_.selectEnvironment) act_.selectEnvironment(id); };
    }
    root.invalidateLayout();
    return;
  }

  if (pickerKind_ == Picker::Layout) {
    auto* header = pickerBox_->add<Label>("3D and 180/360", th.textTitle, FontWeight::SemiBold);
    header->padding = Insets{18, 4, 16, 10};
    pickerBox_->width = 600;
    auto pick = [this](const VideoLayout& l) { if (act_.selectLayout) act_.selectLayout(layoutId(l)); };
    layoutAuto_ = pickerBox_->add<ListItem>("Auto", foundText(layoutFound_), false);
    layoutAuto_->onActivate = [this] { if (act_.selectLayout) act_.selectLayout(""); };
    // A switch of three: one is always on.
    auto choice = [&](const char* title, const std::array<const char*, 3>& names, browse::ActionButton* (&out)[3],
                      std::function<void(int)> press) {
      auto* l = pickerBox_->add<Label>(title, th.textSmall, FontWeight::SemiBold);
      l->color = th.textDim;
      l->padding = Insets{18, 12, 0, 4};
      Node* r = pickerBox_->add<Node>();
      r->axis = Axis::Row;
      r->gap = 10;
      r->padding = Insets{14, 0, 14, 4};
      for (int i = 0; i < 3; ++i) {
        out[i] = r->add<browse::ActionButton>(Icon::None, names[size_t(i)], browse::ActionButton::Kind::Choice);
        out[i]->onActivate = [press, i] { press(i); };
      }
    };
    choice("Video type", {"Flat", "180\xC2\xB0", "360\xC2\xB0"}, layoutKinds_, [this, pick](int i) {
      pick(withProjection(layout_, Projection(i), layoutFound_.layout, frameAspect_));
    });
    choice("3D", {"Off", "Side by side", "Top and bottom"}, layoutEyes_,
           [this, pick](int i) { pick(withPacking(layout_, StereoPacking(i), frameAspect_)); });
    layoutHalf_ = pickerBox_->add<Row>("Half-size pictures", Row::Kind::Toggle);
    layoutHalf_->onActivate = [this, pick] {
      VideoLayout l = layout_;
      l.squeezed = !l.squeezed;
      pick(l);
    };
    layoutSwap_ = pickerBox_->add<Row>("Swap eyes", Row::Kind::Toggle);
    layoutSwap_->last = true;
    layoutSwap_->onActivate = [this, pick] {
      VideoLayout l = layout_;
      l.swapEyes = !l.swapEyes;
      pick(l);
    };
    syncLayoutPicker();
    root.invalidateLayout();
    return;
  }

  bool audio = pickerKind_ == Picker::Audio;
  auto* header = pickerBox_->add<Label>(audio ? "Audio" : "Subtitles", th.textTitle, FontWeight::SemiBold);
  header->padding = Insets{18, 4, 16, 10};

  auto* list = pickerBox_->add<ScrollList>();
  list->align = Align::Stretch;
  list->maxHeight = audio ? 420 : 290;
  std::string type = audio ? "audio" : "sub";
  bool anySelected = false;
  for (auto& t : s.tracks)
    if (t.type == type && t.selected) anySelected = true;
  if (!audio) {
    auto* off = list->add<ListItem>("Off", "", !anySelected);
    off->onActivate = [this] { if (act_.selectSubtitle) act_.selectSubtitle(0); };
  }
  int index = 1;
  for (auto& t : s.tracks) {
    if (t.type != type) continue;
    std::string title, detail;
    trackText(t, index++, title, detail);
    auto* item = list->add<ListItem>(title, detail, t.selected);
    int64_t id = t.id;
    item->onActivate = [this, id, audio] {
      if (audio && act_.selectAudio) act_.selectAudio(id);
      if (!audio && act_.selectSubtitle) act_.selectSubtitle(id);
    };
  }

  if (!audio) {
    auto* sep = pickerBox_->add<Box>();
    sep->height = 1;
    sep->fill = th.separator;
    sep->padding = Insets{0, 4, 0, 4};

    auto row = [&](const char* name) {
      Node* r = pickerBox_->add<Node>();
      r->axis = Axis::Row;
      r->align = Align::Center;
      r->padding = Insets{16, 2, 4, 2};
      r->height = 64;
      auto* l = r->add<Label>(name, th.textBody, FontWeight::Medium);
      l->grow = 1;
      return r;
    };
    Node* size = row("Size");
    auto* minus = size->add<Button>(Icon::Minus);
    minus->onActivate = [this] { if (act_.subtitleScale) act_.subtitleScale(-0.1); };
    subScaleValue_ = size->add<Label>("100%", th.textBody, FontWeight::Medium);
    subScaleValue_->width = 86;
    subScaleValue_->textAlign = Align::Center;
    auto* plus = size->add<Button>(Icon::Plus);
    plus->onActivate = [this] { if (act_.subtitleScale) act_.subtitleScale(0.1); };

    Node* pos = row("Position");
    auto* up = pos->add<Button>(Icon::Up);
    up->onActivate = [this] { if (act_.subtitlePosition) act_.subtitlePosition(-5); };
    auto* spacer = pos->add<Node>();
    spacer->width = 86;
    auto* down = pos->add<Button>(Icon::Down);
    down->onActivate = [this] { if (act_.subtitlePosition) act_.subtitlePosition(5); };
    plus->navNext[int(Dir::Down)] = down;
    minus->navNext[int(Dir::Down)] = up;
    down->navNext[int(Dir::Up)] = plus;
    up->navNext[int(Dir::Up)] = minus;
  }
  root.invalidateLayout();
}

void PlayerUI::openPicker(Picker p, const PlayerState& s, FocusManager& focus,
                          std::vector<PointerRouter*> routers, FontSystem& fonts) {
  if (p == Picker::None) return closePicker(focus, routers);
  focus.forgetWithin(&picker.root);
  for (auto* r : routers) r->forgetWithin(&picker.root);
  pickerKind_ = p;
  rebuildPicker(s);
  picker.root.setVisible(true);
  // Focus the selected item, or the first one.
  std::vector<Node*> items;
  collectFocusable(picker.root, items);
  Node* target = items.empty() ? nullptr : items[0];
  for (Node* n : items)
    if (auto* li = dynamic_cast<ListItem*>(n); li && li->selected) {
      target = n;
      break;
    } else if (auto* ei = dynamic_cast<EnvCard*>(n); ei && ei->selected) {
      target = n;
      break;
    }
  // Lay out now so the list can scroll the target into view.
  layout(picker.root, {0, 0, float(picker.width), float(picker.height)}, fonts);
  focus.setFocus(target);
}

void PlayerUI::closePicker(FocusManager& focus, std::vector<PointerRouter*> routers) {
  if (pickerKind_ == Picker::None) return;
  Node* back = pickerKind_ == Picker::Audio         ? static_cast<Node*>(audio_)
               : pickerKind_ == Picker::Environment ? static_cast<Node*>(env_)
               : pickerKind_ == Picker::Layout      ? static_cast<Node*>(layoutButton_)
                                                    : subs_;
  focus.forgetWithin(&picker.root);
  for (auto* r : routers) r->forgetWithin(&picker.root);
  pickerKind_ = Picker::None;
  picker.root.setVisible(false);
  picker.root.clearChildren();
  pickerBox_ = nullptr;
  subScaleValue_ = nullptr;
  layoutAuto_ = nullptr;
  layoutHalf_ = layoutSwap_ = nullptr;
  focus.setFocus(back);
}

void PlayerUI::setEnvironments(std::vector<EnvChoice> list, const std::string& current) {
  if (pickerKind_ == Picker::Environment && list.size() == envChoices_.size()) {
    // Open: move the check without rebuilding (focus stays where it is).
    std::vector<Node*> items;
    collectFocusable(picker.root, items);
    for (size_t i = 0; i < items.size() && i < list.size(); ++i)
      if (auto* e = dynamic_cast<EnvCard*>(items[i]); e && e->selected != (list[i].id == current)) {
        e->selected = list[i].id == current;
        e->invalidate();
      }
  }
  envChoices_ = std::move(list);
  envCurrent_ = current;
}

}  // namespace mt
