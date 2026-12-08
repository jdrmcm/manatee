#include "app/player_ui.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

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

// One environment in the picker: a check for the current one, its
// thumbnail (black for Void) and its name.
class EnvItem : public Node {
 public:
  EnvItem(std::string name, const media::ImageRequest& thumb, bool selected) : selected(selected), name_(std::move(name)) {
    focusable = true;
    slot_.set(thumb);
  }
  bool selected;
  Vec2 measureContent(FontSystem& fonts) override {
    if (!shaped_) {
      text_ = fonts.shape(name_, theme().textBody, FontWeight::Medium);
      shaped_ = true;
    }
    return {std::ceil(56 + kThumbW + 20 + text_.width + theme().space5), 92};
  }
  bool animateSelf(float dt) override {
    bool redraw = false;
    bool more = slot_.step(redraw);
    if (redraw) invalidate();
    return more;
  }
  void drawSelf(Painter& p) override {
    const Theme& th = theme();
    float f = focusAnim, h = hoverAnim;
    Rect r = frame.inset(2);
    if (h * (1 - f) > 0.001f) p.rect(r, th.radiusItem, th.hover.withAlpha(h * (1 - f)));
    if (f > 0.001f) p.rect(r, th.radiusItem, th.focus.withAlpha(f * f * f));
    Color fg = mix(th.text, th.textOnFocus, f);
    if (selected) drawIcon(p, Icon::Check, {r.x + 28, r.center().y}, 24, mix(th.accent, fg, f));
    Rect img{r.x + 56, std::round(r.center().y - kThumbH * 0.5f), kThumbW, kThumbH};
    p.rect(img, 10, Color::hex(0x050608FF));
    if (slot_.req.valid()) slot_.draw(p, img, 10, Color{1, 1, 1, 1});
    float x = img.right() + 20;
    float baseline = r.center().y + (text_.ascender + text_.descender) * 0.5f;
    p.text(text_, {x, std::round(baseline)}, fg);
  }

 private:
  static constexpr float kThumbW = 128, kThumbH = 64;
  std::string name_;
  ShapedText text_;
  bool shaped_ = false;
  ImageSlot slot_;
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

// Panel textures keep a margin so shadows have room.
constexpr float kMargin = 20;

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
  root.align = Align::Stretch;
  upNextBox_ = root.add<Box>();
  upNextBox_->fill = th.panel;
  upNextBox_->border = th.panelBorder;
  upNextBox_->radius = 24;
  upNextBox_->shadowBlur = 18;
  upNextBox_->axis = Axis::Row;
  upNextBox_->padding = Insets::all(18);
  upNextBox_->gap = 22;
  upNextBox_->align = Align::Center;
  upNextImage_ = upNextBox_->add<Image>();
  upNextImage_->width = 300;
  upNextImage_->height = 169;
  upNextImage_->radius = 14;
  Node* col = upNextBox_->add<Node>();
  col->axis = Axis::Column;
  col->gap = 6;
  col->grow = 1;
  col->align = Align::Stretch;
  auto* heading = col->add<Label>("Up Next", th.textSmall, FontWeight::SemiBold);
  heading->accentColor = true;
  upNextTitle_ = col->add<Label>("", th.textBody, FontWeight::SemiBold);
  upNextTitle_->setWrap(370, 1);
  upNextDetail_ = col->add<Label>("", th.textSmall);
  upNextDetail_->setWrap(370, 2);
  upNextDetail_->color = th.textDim;
  Node* buttons = col->add<Node>();
  buttons->axis = Axis::Row;
  buttons->gap = th.space3;
  buttons->align = Align::Center;
  buttons->padding = Insets{0, 8, 0, 0};
  upNextPlay_ = buttons->add<Button>(Icon::Next, "Play", Button::Style::Pill);
  upNextPlay_->iconSize = 24;
  upNextPlay_->setSelected(true);  // reads as the main action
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
  chapter_->setVisible(false);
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
  controlsBox_->height = 224 - 2 * kMargin;
  controlsBox_->fill = th.panel;
  controlsBox_->border = th.panelBorder;
  controlsBox_->radius = th.radiusPanel;
  controlsBox_->shadowBlur = 16;
  controlsBox_->axis = Axis::Column;
  controlsBox_->padding = Insets{28, 6, 28, 14};
  controlsBox_->align = Align::Stretch;

  scrub_ = controlsBox_->add<ScrubBar>();
  scrub_->onSeek = [this](double t, bool final) { if (act_.seek) act_.seek(t, final); };

  Node* row = controlsBox_->add<Node>();
  row->axis = Axis::Row;
  row->align = Align::Center;
  row->height = 76;

  Node* left = row->add<Node>();
  left->axis = Axis::Column;
  left->width = 320;
  left->justify = Align::Center;
  time_ = left->add<Label>("0:00 / 0:00", th.textBody, FontWeight::Medium);
  chapter_ = left->add<Label>("", th.textSmall);
  chapter_->color = th.textDim;
  chapter_->visible = false;

  row->add<Node>()->grow = 1;
  Node* mid = row->add<Node>();
  mid->axis = Axis::Row;
  mid->gap = th.space4;
  mid->align = Align::Center;
  auto* back = skipBack_ = mid->add<Button>(Icon::SkipBack);
  back->onActivate = [this] { if (act_.skip) act_.skip(-10); };
  play_ = mid->add<Button>(Icon::Pause);
  play_->iconSize = 34;
  play_->onActivate = [this] { if (act_.togglePause) act_.togglePause(); };
  auto* fwd = skipFwd_ = mid->add<Button>(Icon::SkipForward);
  fwd->onActivate = [this] { if (act_.skip) act_.skip(10); };
  row->add<Node>()->grow = 1;

  Node* right = row->add<Node>();
  right->axis = Axis::Row;
  right->width = 320;
  right->justify = Align::End;
  right->align = Align::Center;
  right->gap = th.space2;
  audio_ = right->add<Button>(Icon::Audio);
  subs_ = right->add<Button>(Icon::Subtitles);
  // YouTube videos only: the comments beside the screen.
  comments_ = right->add<Button>(Icon::Comment);
  comments_->visible = false;
  // Down from the transport lands on the quick bar, not the track buttons.
  scrub_->navNext[int(Dir::Down)] = play_;
}

void PlayerUI::buildQuickBar() {
  const Theme& th = theme();
  Node& root = quickBar.root;
  root.padding = Insets::all(kMargin);
  root.justify = Align::Center;
  root.align = Align::Center;
  quickBox_ = root.add<Box>();
  quickBox_->fill = th.panel;
  quickBox_->border = th.panelBorder;
  quickBox_->radius = 34;
  quickBox_->shadowBlur = 14;
  quickBox_->axis = Axis::Column;
  quickBox_->align = Align::Center;
  // Room for a focused tile to grow without crossing the edge.
  quickBox_->padding = Insets::all(th.space3);
  quickBox_->gap = th.space1;

  auto row = [&] {
    Node* r = quickBox_->add<Node>();
    r->axis = Axis::Row;
    r->gap = th.space1;
    r->align = Align::Center;
    return r;
  };
  auto sep = [&](Node* r) {
    auto* b = r->add<Box>();
    b->width = 2;
    b->height = 48;
    b->fill = Color::hex(0xFFFFFF1C);
  };
  auto tile = [&](Node* r, Icon icon, const char* label, std::function<void()> f) {
    auto* b = r->add<Button>(icon, label, Button::Style::Tile);
    b->onActivate = std::move(f);
    return b;
  };

  // The screen: curve, plane mode, placement. Size, distance and turn
  // come from grabbing the screen and its corners.
  Node* screen = row();
  curve_ = tile(screen, Icon::Flat, "Flat", [this] { if (act_.toggleCurve) act_.toggleCurve(); });
  sep(screen);
  plane_ = tile(screen, Icon::Plane, "Plane", [this] { if (act_.togglePlane) act_.togglePlane(); });
  // Follow, Lock or Pinned: one tile that steps through them.
  follow_ = tile(screen, Icon::Follow, "Follow", [this] { if (act_.togglePlacement) act_.togglePlacement(); });

  // The view: passthrough, the environment (its picker), brightness, night.
  Node* view = row();
  passthrough_ = tile(view, Icon::Window, "Passthrough", [this] { if (act_.togglePassthrough) act_.togglePassthrough(); });
  env_ = tile(view, Icon::Landscape, "Void", [this] { if (act_.openEnvironments) act_.openEnvironments(); });
  sep(view);
  dimmer_ = view->add<Button>(Icon::Minus);
  dimmer_->onActivate = [this] { if (act_.brightness) act_.brightness(-1); };
  level_ = view->add<Button>(Icon::Sun, "100%", Button::Style::Tile);
  level_->focusable = false;
  brighter_ = view->add<Button>(Icon::Plus);
  brighter_->onActivate = [this] { if (act_.brightness) act_.brightness(1); };
  night_ = tile(view, Icon::Moon, "Night", [this] { if (act_.toggleNight) act_.toggleNight(); });
}

void PlayerUI::buildDock() {
  const Theme& th = theme();
  Node& root = dock.root;
  root.padding = Insets::all(kMargin);
  root.justify = Align::Center;
  root.align = Align::Center;
  dockBox_ = root.add<Box>();
  dockBox_->fill = th.panel;
  dockBox_->border = th.panelBorder;
  dockBox_->radius = 42;
  dockBox_->shadowBlur = 12;
  dockBox_->axis = Axis::Row;
  dockBox_->align = Align::Center;
  dockBox_->padding = Insets::all(th.space2);
  dockBox_->gap = th.space2;
  auto* back = dockBox_->add<Button>(Icon::Back);
  back->onActivate = [this] { if (act_.back) act_.back(); };
  auto* menu = dockBox_->add<Button>(Icon::Menu);
  menu->onActivate = [this] { if (act_.menu) act_.menu(); };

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
  box->shadowBlur = 12;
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
  noticeBox_->fill = th.panel;
  noticeBox_->border = th.panelBorder;
  noticeBox_->radius = 36;
  noticeBox_->shadowBlur = 12;
  noticeBox_->padding = Insets{th.space6, th.space4, th.space6, th.space4};
  noticeText_ = noticeBox_->add<Label>("", th.textTitle, FontWeight::Medium);
}

void PlayerUI::setNotice(const std::string& text) { noticeText_->setText(text); }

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
    time_->setText(formatTime(shown) + " / " + formatTime(s.duration));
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
  curve_->setIcon(curved ? Icon::Curved : Icon::Flat);
  curve_->setLabel(curved ? "Curved" : "Flat");
  passthrough_->setSelected(v.passthrough && v.passthroughAvailable);
  if (passthrough_->enabled != v.passthroughAvailable) {
    passthrough_->enabled = v.passthroughAvailable;
    passthrough_->invalidate();
  }
  env_->setLabel(v.environmentName);
  env_->setSelected(pickerKind_ == Picker::Environment);
  char pct[16];
  std::snprintf(pct, sizeof pct, "%d%%", int(std::lround(v.brightness * 100)));
  level_->setLabel(pct);
  night_->setSelected(v.night);
  plane_->setSelected(v.plane);
  // Outside plane mode Follow does nothing: the screen is locked.
  Placement mode = v.placement == Placement::Follow && !v.plane ? Placement::Lock : v.placement;
  follow_->setIcon(mode == Placement::Follow ? Icon::Follow : mode == Placement::Lock ? Icon::Lock : Icon::Pin);
  follow_->setLabel(mode == Placement::Follow ? "Follow" : mode == Placement::Lock ? "Lock" : "Pinned");
  follow_->setSelected(mode == Placement::Pinned);
  if (subScaleValue_) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%d%%", int(s.subScale * 100 + 0.5));
    subScaleValue_->setText(buf);
  }
  if (pickerKind_ != Picker::None) {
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

void PlayerUI::rebuildPicker(const PlayerState& s) {
  const Theme& th = theme();
  Node& root = picker.root;
  root.clearChildren();
  subScaleValue_ = nullptr;
  root.padding = Insets::all(kMargin);
  root.align = Align::End;  // sits on the panel's bottom edge, grows upward
  root.justify = Align::End;
  pickerBox_ = root.add<Box>();
  pickerBox_->fill = th.popup;
  pickerBox_->border = th.panelBorder;
  pickerBox_->radius = 24;
  pickerBox_->shadowBlur = 20;
  pickerBox_->axis = Axis::Column;
  pickerBox_->padding = Insets{12, 16, 12, 12};
  pickerBox_->gap = th.space1;
  pickerBox_->align = Align::Stretch;
  pickerBox_->width = 520;

  if (pickerKind_ == Picker::Environment) {
    auto* header = pickerBox_->add<Label>("Environment", th.textSmall, FontWeight::SemiBold);
    header->color = th.textDim;
    header->padding = Insets{16, 4, 16, 8};
    auto* list = pickerBox_->add<ScrollList>();
    list->align = Align::Stretch;
    list->maxHeight = 500;
    for (auto& e : envChoices_) {
      auto* item = list->add<EnvItem>(e.name, e.thumb, e.id == envCurrent_);
      std::string id = e.id;
      item->onActivate = [this, id] { if (act_.selectEnvironment) act_.selectEnvironment(id); };
    }
    root.invalidateLayout();
    return;
  }

  bool audio = pickerKind_ == Picker::Audio;
  auto* header = pickerBox_->add<Label>(audio ? "Audio" : "Subtitles", th.textSmall, FontWeight::SemiBold);
  header->color = th.textDim;
  header->padding = Insets{16, 4, 16, 8};

  auto* list = pickerBox_->add<ScrollList>();
  list->align = Align::Stretch;
  list->maxHeight = audio ? 480 : 330;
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
    sep->fill = Color::hex(0xFFFFFF1A);
    sep->padding = Insets{0, 4, 0, 4};

    auto row = [&](const char* name) {
      Node* r = pickerBox_->add<Node>();
      r->axis = Axis::Row;
      r->align = Align::Center;
      r->padding = Insets{16, 2, 4, 2};
      r->height = 72;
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
    } else if (auto* ei = dynamic_cast<EnvItem*>(n); ei && ei->selected) {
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
                                                    : subs_;
  focus.forgetWithin(&picker.root);
  for (auto* r : routers) r->forgetWithin(&picker.root);
  pickerKind_ = Picker::None;
  picker.root.setVisible(false);
  picker.root.clearChildren();
  pickerBox_ = nullptr;
  subScaleValue_ = nullptr;
  focus.setFocus(back);
}

void PlayerUI::setEnvironments(std::vector<EnvChoice> list, const std::string& current) {
  if (pickerKind_ == Picker::Environment && list.size() == envChoices_.size()) {
    // Open: move the check without rebuilding (focus stays where it is).
    std::vector<Node*> items;
    collectFocusable(picker.root, items);
    for (size_t i = 0; i < items.size() && i < list.size(); ++i)
      if (auto* e = dynamic_cast<EnvItem*>(items[i]); e && e->selected != (list[i].id == current)) {
        e->selected = list[i].id == current;
        e->invalidate();
      }
  }
  envChoices_ = std::move(list);
  envCurrent_ = current;
}

}  // namespace mt
