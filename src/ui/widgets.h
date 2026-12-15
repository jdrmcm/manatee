// Widgets shared by the player and the library pages, and the drawing
// helpers that give every control the same hover, focus and press states
// (docs/ui.md).
#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "media/image_loader.h"
#include "ui/node.h"
#include "ui/style.h"

namespace mt::ui {

enum class Icon {
  None, Play, Pause, SkipBack, SkipForward, Audio, Subtitles,
  Curved, Flat, Check, Minus, Plus, Up, Down, Back, Move,
  Search, Home, Grid, Erase, Space, Restart, Star, Sort, Filter, Close, Next, Right,
  Download, Trash, Card, Plane, Warning, Clock,
  Landscape, Window, Sun, Moon, Follow, Lock, Menu, Globe, Pin, Gear, Comment, Heart, Like,
  Folder, Link, Phone, Server, Film, Power, Goggles
};

void drawIcon(Painter& p, Icon icon, Vec2 center, float size, Color c);

// ---------------------------------------------------------------- states

// A control's state right now, from its node's animations. `lift` is
// hover or shown focus, whichever is more: both raise a control.
struct Look {
  float hover = 0, focus = 0, press = 0, lift = 0;
};
Look lookOf(const Node& n);
// `frame` scaled about its center: up to `scale` at full lift, down a
// little under a press.
Rect liftedRect(const Rect& frame, const Look& k, float scale);
// The soft shadow under a control: none at rest unless `rest`, growing
// with lift.
void drawElevation(Painter& p, const Rect& r, float radius, float lift, bool rest = false);
// Light across the top of a lifted surface, fading down.
void drawSheen(Painter& p, const Rect& r, float radius, float k);
// The press's brightening.
void drawFlash(Painter& p, const Rect& r, float radius, float press);
// The keyboard focus ring, just outside `r`.
void drawFocusRing(Painter& p, const Rect& r, float radius, float k);
// A frosted panel: shaded fill, hairline border and shadow.
void drawSurface(Painter& p, const Rect& r, float radius, float shadowBlur, bool popup = false);
// A chevron pointing right: the row opens something.
void drawChevron(Painter& p, Vec2 center, float size, Color c);

// A rounded surface with optional border and shadow. `frosted` draws the
// shared panel surface instead of a flat fill.
class Box : public Node {
 public:
  Color fill{0, 0, 0, 0};
  Color border{0, 0, 0, 0};
  float radius = 0;
  float shadowBlur = 0;
  bool frosted = false;
  bool popup = false;  // frosted, in the lighter popup shade
  bool tile = false;   // drawn as a tile at rest (the view menu)
  void drawSelf(Painter& p) override;
};

// Text. With `maxWidth` set it wraps at spaces, up to `maxLines` lines
// (0: no limit), and ends the last line with an ellipsis when cut.
class Label : public Node {
 public:
  Label(std::string text = {}, int px = 24, FontWeight w = FontWeight::Regular)
      : text_(std::move(text)), px_(px), weight_(w) {
    // Page headings get the style's treatment (ui/style.h).
    if (w == FontWeight::SemiBold)
      role = px == type::kPageHero ? TextRole::Hero : px == type::kPageTitle ? TextRole::Title
           : px == type::kSection ? TextRole::Section : TextRole::Plain;
  }
  void setText(const std::string& t);
  const std::string& text() const { return text_; }
  void setSize(int px) { if (px != px_) { px_ = px; shaped_ = false; invalidateLayout(); } }
  void setRole(TextRole r) { if (r != role) { role = r; shaped_ = false; invalidateLayout(); } }
  TextRole role = TextRole::Plain;
  void setWrap(float maxWidth, int maxLines);
  // The wrapped text was cut at maxLines (known after layout).
  bool truncated() const { return truncated_; }
  Color color = theme().text;
  // Draw in the accent instead of `color` (follows a change of accent).
  bool accentColor = false;
  Align textAlign = Align::Start;
  float lineSpacing = 1.3f;  // line height as a multiple of the pixel size
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;

 private:
  void ensureShaped(FontSystem& fonts);
  std::string text_;
  int px_;
  int shownPx_ = 0;  // px_ as the style draws it
  FontWeight weight_;
  float maxWidth_ = 0;
  int maxLines_ = 1;
  std::vector<ShapedText> lines_;
  float textWidth_ = 0;
  bool shaped_ = false;
  bool truncated_ = false;
};

// One image drawn from the texture cache, with a fade-in when it arrives
// (none when it was already in memory). Cropped to fill, or contained.
struct ImageSlot {
  media::ImageRequest req;
  float alpha = 0;
  bool sawLoading = false;
  // True if the request changed.
  bool set(const media::ImageRequest& r);
  // Keeps the load wanted and advances the fade. Sets `redraw` when the
  // look changed; returns true while still fading.
  bool step(bool& redraw);
  // Draws nothing until the texture is ready.
  void draw(Painter& p, Rect frame, float radius, Color tint, bool contain = false,
            Vec2 focus = {0.5f, 0.5f}) const;
  // Where draw() would put the texture: false while it is not ready.
  bool resolve(Rect frame, bool contain, Vec2 focus, unsigned& tex, Rect& dst, Rect& uv) const;
};

// Artwork node: an ImageSlot with a placeholder.
class Image : public Node {
 public:
  void setRequest(const media::ImageRequest& r) { if (slot_.set(r)) invalidate(); }
  const media::ImageRequest& request() const { return slot_.req; }
  float radius = 0;
  Color placeholder = theme().placeholder;
  Color tint{1, 1, 1, 1};
  // Fit inside the frame instead of filling it (logos).
  bool contain = false;
  // Where the crop or fit sits: 0 top/left .. 1 bottom/right.
  Vec2 focus{0.5f, 0.5f};
  bool ready() const { return slot_.alpha >= 1; }
  void drawSelf(Painter& p) override;
  bool animateSelf(float dt) override;

 private:
  ImageSlot slot_;
};

// Focusable button for the player panels. Round: icon only, in a circle.
// Pill: icon and label in a row.
// `primary` fills it light with a dark glyph (Play); `quiet` leaves it bare
// until the ray points at it (transport and track buttons). Selected
// means on: an accent fill.
class Button : public Node {
 public:
  enum class Style { Round, Pill };
  Button(Icon icon, std::string label = {}, Style style = Style::Round);
  void setIcon(Icon i) { if (i != icon_) { icon_ = i; invalidate(); } }
  void setLabel(const std::string& l);
  void setSelected(bool s) { if (s != selected_) { selected_ = s; invalidate(); } }
  bool selected() const { return selected_; }
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;
  float iconSize = 30;
  bool primary = false;
  bool quiet = false;
  bool danger = false;  // red glass: quits
  // Hold to act: with holdSeconds set, a press held that long on the
  // button calls onHold, while a lighter fill sweeps across it from the
  // left. Letting go early or moving off drains the fill; a plain click
  // does nothing.
  float holdSeconds = 0;
  std::function<void()> onHold;
  float holdAmount() const { return hold_; }
  bool animateSelf(float dt) override;

 private:
  Icon icon_;
  std::string label_;
  Style style_;
  bool selected_ = false;
  float hold_ = 0;     // 0 to 1, how far the hold has come
  bool held_ = false;  // onHold ran for this press
  ShapedText shaped_;
  bool shapedValid_ = false;
};

// A control tile for the player's view menu: a round icon well, a title
// and its value beside it. On (a switch that is on) fills the well with
// the accent. `chevron` marks a tile that opens a list.
class Tile : public Node {
 public:
  Tile(Icon icon, std::string title, std::string value = {});
  void setIcon(Icon i) { if (i != icon_) { icon_ = i; invalidate(); } }
  void setValue(const std::string& v);
  void setTitle(const std::string& t);
  void setOn(bool on) { if (on != on_) { on_ = on; invalidate(); } }
  bool on() const { return on_; }
  bool chevron = false;
  // Artwork in place of the icon well (the environment's picture).
  void setImage(const media::ImageRequest& r) { if (image_.set(r)) invalidate(); }
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;
  bool animateSelf(float dt) override;
  float minWidth = 0;
  static constexpr float kHeight = 68;
  static constexpr float kWell = 22;  // the icon well's radius
  static constexpr float kArtW = 72;  // the picture in place of the well

 private:
  Icon icon_;
  std::string title_, value_;
  bool on_ = false;
  ShapedText titleShaped_, valueShaped_;
  bool shapedValid_ = false;
  ImageSlot image_;
};

// A row in a picker list: title, optional detail, check mark when selected.
class ListItem : public Node {
 public:
  ListItem(std::string title, std::string detail, bool selected);
  void setDetail(const std::string& d);
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;
  bool selected;

 private:
  std::string title_, detail_;
  ShapedText titleShaped_, detailShaped_;
  bool shapedValid_ = false;
};

// A row of a grouped list (Settings): an optional icon, a title with an
// optional line under it, and on the right a value and what pressing
// does. Chevron: opens a list or a page. Toggle: the value reads On or
// Off, in the accent when on. Action: the title is the action (Sign out),
// in the accent or, `danger`, in red. Info: not pressable.
class Row : public Node {
 public:
  enum class Kind { Chevron, Toggle, Action, Info };
  Row(std::string title, Kind kind = Kind::Chevron, Icon icon = Icon::None);
  void setTitle(const std::string& t);
  void setSubtitle(const std::string& s);
  void setValue(const std::string& v);
  void setOn(bool on);
  bool on() const { return on_; }
  void setIcon(Icon i) { if (i != icon_) { icon_ = i; invalidate(); } }
  const std::string& value() const { return value_; }
  bool danger = false;
  // The value in the accent (a live state, the local address in use).
  bool valueAccent = false;
  // The value's icon, before it (the address in use: home or globe).
  Icon valueIcon = Icon::None;
  // A round picture in front of the title (an account).
  void setImage(const media::ImageRequest& r) { if (image_.set(r)) invalidate(); }
  void clearImage() { if (image_.set({})) invalidate(); }
  // Where the line under the title wraps.
  float wrapWidth = 520;
  Vec2 measureContent(FontSystem& fonts) override;
  bool animateSelf(float dt) override;
  void drawSelf(Painter& p) override;
  bool last = false;  // no separator under it

 private:
  void shape(FontSystem& fonts);
  std::string title_, subtitle_, value_;
  Kind kind_;
  Icon icon_;
  bool on_ = false;
  ShapedText titleS_, valueS_;
  std::vector<ShapedText> subtitleS_;
  bool shaped_ = false;
  ImageSlot image_;
};

// A group of rows on a rounded surface, with a heading above it and a
// note under it (both optional). Rows go into `rows`.
class Group : public Node {
 public:
  // `width`: the group's width, for wrapping the note and row lines.
  explicit Group(float width, const std::string& heading = {}, const std::string& note = {});
  Node* rows;
  Label* heading = nullptr;
  Label* note = nullptr;
  Row* addRow(std::string title, Row::Kind kind = Row::Kind::Chevron, Icon icon = Icon::None);
  // Marks the last visible row, so it has no separator under it.
  void afterArrange() override;
  void setNote(const std::string& text);
  void drawSelf(Painter& p) override;

 private:
  float width_;
};

// Vertical list that scrolls to keep the focused child in view.
// How far a scrolling list's clip reaches past its sides across the
// scroll (in effect, no clip that way).
constexpr float kClipSlack = 4096;

class ScrollList : public Node {
 public:
  ScrollList() { axis = Axis::Column; }
  void draw(Painter& p) override;
  bool animateSelf(float dt) override;
  Vec2 adjustMeasured(Vec2 size) override;
  void afterArrange() override;
  void revealChild(Node* descendant) override;
  bool scrollBy(Vec2 delta) override;
  bool canScroll(bool horizontal) const override { return !horizontal && maxScroll() > 0; }
  void beginDragScroll() override { drag_.begin(scroll); }
  void dragScroll(float d) override;
  void endDragScroll(float v) override { drag_.release(scroll, v, maxScroll()); }
  void scrollTo(Node* child);
  float maxHeight = 400;
  // With `anchor` >= 0 the focused child's top rests this far below the
  // list's top, instead of the list scrolling as little as it can.
  float anchor = -1;
  // Extra room kept above and below the focused child.
  float margin = 0;
  Smoothed scroll{0, 0.08f};

 private:
  float maxScroll() const { return std::max(0.f, contentHeight_ - frame.h); }
  float contentHeight_ = 0;
  DragScroll drag_;
};

// A scrub preview: a texture and the part of it holding the thumbnail.
struct Preview {
  unsigned texture = 0;
  int width = 0, height = 0;  // thumbnail size in pixels
  Rect uv{0, 0, 1, 1};
};

// Seek bar with chapter marks, hover time and drag to seek.
class ScrubBar : public Node {
 public:
  ScrubBar();
  void setTimes(double position, double duration, double cached);
  void setChapters(std::vector<double> chapters);
  std::function<void(double t, bool final)> onSeek;
  // Hook for scrub preview thumbnails: fills `out` and returns true, or
  // returns false when there is none (yet) for that time.
  std::function<bool(double t, Preview& out)> previewProvider;
  bool dragging() const { return dragging_; }
  double displayPosition() const { return dragging_ ? dragTime_ : position_; }

  bool onNav(Dir d) override;
  void onPointer(const PointerEvent& e) override;
  bool wantsDrag() const override { return true; }
  void drawSelf(Painter& p) override;
  bool animateSelf(float dt) override;
  Vec2 measureContent(FontSystem& fonts) override { return {200, 72}; }
  double stepSeconds = 10;

 private:
  Rect trackRect() const;
  double timeAt(float x) const;
  double position_ = 0, duration_ = 0, cached_ = 0;
  std::vector<double> chapters_;
  float navHold_ = 0;  // seconds the bubble stays after a stick step
  bool dragging_ = false;
  double dragTime_ = 0;
  float hoverX_ = -1;
  Smoothed hoverAlpha_{0, 0.08f};
};

std::string formatTime(double seconds);

}  // namespace mt::ui
