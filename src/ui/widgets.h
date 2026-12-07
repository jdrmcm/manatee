// Widgets for the player and, later, the library browser.
#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "media/image_loader.h"
#include "ui/node.h"

namespace mt::ui {

enum class Icon {
  None, Play, Pause, SkipBack, SkipForward, Audio, Subtitles, Seat, Cinema, Bed,
  Curved, Flat, Recenter, Check, Minus, Plus, Up, Down, Back, Move,
  Search, Home, Grid, Erase, Space, Restart, Star, Sort, Filter, Close, Next, Right,
  Download, Trash, Card, Plane, Warning, Clock,
  Void, Theater, Window, Eye, Sun, Moon, Adjust, Follow, Lock, Menu, Globe, Pin, Gear, Comment, Heart, Like
};

void drawIcon(Painter& p, Icon icon, Vec2 center, float size, Color c);

// A rounded surface with optional border and shadow.
class Box : public Node {
 public:
  Color fill{0, 0, 0, 0};
  Color border{0, 0, 0, 0};
  float radius = 0;
  float shadowBlur = 0;
  void drawSelf(Painter& p) override;
};

// Text. With `maxWidth` set it wraps at spaces, up to `maxLines` lines
// (0: no limit), and ends the last line with an ellipsis when cut.
class Label : public Node {
 public:
  Label(std::string text = {}, int px = 24, FontWeight w = FontWeight::Regular)
      : text_(std::move(text)), px_(px), weight_(w) {}
  void setText(const std::string& t);
  const std::string& text() const { return text_; }
  void setSize(int px) { if (px != px_) { px_ = px; shaped_ = false; invalidateLayout(); } }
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
};

// Artwork node: an ImageSlot with a placeholder.
class Image : public Node {
 public:
  void setRequest(const media::ImageRequest& r) { if (slot_.set(r)) invalidate(); }
  const media::ImageRequest& request() const { return slot_.req; }
  float radius = 0;
  Color placeholder = Color::hex(0x23262CFF);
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

// Focusable button. Round: icon only. Pill: icon and label in a row.
// Tile: icon over a small caption.
class Button : public Node {
 public:
  enum class Style { Round, Pill, Tile };
  Button(Icon icon, std::string label = {}, Style style = Style::Round);
  void setIcon(Icon i) { if (i != icon_) { icon_ = i; invalidate(); } }
  void setLabel(const std::string& l);
  void setSelected(bool s) { if (s != selected_) { selected_ = s; invalidate(); } }
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;
  float iconSize = 30;

 private:
  Icon icon_;
  std::string label_;
  Style style_;
  bool selected_ = false;
  ShapedText shaped_;
  bool shapedValid_ = false;
};

// A row in a picker list: title, optional detail, check mark when selected.
class ListItem : public Node {
 public:
  ListItem(std::string title, std::string detail, bool selected);
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;
  bool selected;

 private:
  std::string title_, detail_;
  ShapedText titleShaped_, detailShaped_;
  bool shapedValid_ = false;
};

// Vertical list that scrolls to keep the focused child in view.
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
