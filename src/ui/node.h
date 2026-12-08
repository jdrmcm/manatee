// UI tree: nodes with flex-style layout (row, column, stack), hover, press
// and focus state, and per-node animation. Panels own a tree and render it
// into a texture; nothing here knows about 3D or input devices.
#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "gfx/painter.h"
#include "ui/anim.h"
#include "ui/theme.h"

namespace mt::ui {

enum class Dir { Up, Down, Left, Right };
enum class Axis { Row, Column, Stack };
enum class Align { Start, Center, End, Stretch };

struct Insets {
  float l = 0, t = 0, r = 0, b = 0;
  static Insets all(float v) { return {v, v, v, v}; }
  static Insets xy(float x, float y) { return {x, y, x, y}; }
};

struct PointerEvent {
  enum Type { Down, Move, Up, Cancel } type;
  Vec2 pos;  // panel pixels
};

class Node;

// Told when a node is destroyed, so holders of raw node pointers (focus,
// pointer routers) can let go. Virtual lists destroy nodes as they scroll.
class NodeObserver {
 public:
  virtual void nodeDestroyed(Node* n) = 0;
};
void addNodeObserver(NodeObserver* o);
void removeNodeObserver(NodeObserver* o);

class Node {
 public:
  Node() = default;
  virtual ~Node();
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;

  template <class T, class... A>
  T* add(A&&... args) {
    auto n = std::make_unique<T>(std::forward<A>(args)...);
    T* raw = n.get();
    raw->parent = this;
    children.push_back(std::move(n));
    return raw;
  }
  void clearChildren() { children.clear(); invalidateLayout(); }
  // Removes and destroys one child.
  void removeChild(Node* child);

  // Tree
  Node* parent = nullptr;
  std::vector<std::unique_ptr<Node>> children;

  // Layout input
  Axis axis = Axis::Stack;
  float width = -1, height = -1;  // fixed size, or -1 for content size
  float grow = 0;                 // share of spare space along the parent's axis
  Insets padding;
  float gap = 0;
  Align align = Align::Start;    // cross axis
  Align justify = Align::Start;  // main axis (Stretch acts like Start)
  bool visible = true;

  // Layout output, absolute panel pixels
  Rect frame;
  Vec2 measured;

  // Interaction
  bool focusable = false;
  bool enabled = true;
  // A scrolling list reveals this node whole when focus lands inside it
  // (a row of cards), instead of its own direct child.
  bool revealTarget = false;
  bool hovered = false, focused = false, pressed = false;
  // Focus shows (ring and lift) only after the stick or keys moved it; a
  // pointer click focuses without showing it, so a pressed button does
  // not stay lit. FocusManager sets both.
  bool focusShown = true;
  std::function<void()> onActivate;
  // Explicit neighbours for directional focus, when geometry is not enough.
  Node* navNext[4] = {nullptr, nullptr, nullptr, nullptr};

  Smoothed hoverAnim{0, motion::kHoverTau}, focusAnim{0, motion::kFocusTau}, pressAnim{0, motion::kPressTau};
  // A press as drawn: the held press, or the pulse a click or key press
  // leaves behind (a quick dip that eases back).
  float pressAmount() const;
  // Starts the pulse. Activation calls it (trigger()).
  void pulse() { pulseTime_ = 0; invalidate(); }
  // Pulses, then activates: what a click or the confirm key does.
  void trigger() { pulse(); activate(); }

  virtual Vec2 measureContent(FontSystem& fonts);  // size of own content
  virtual void drawSelf(Painter& p) {}
  virtual bool animateSelf(float dt) { return false; }
  virtual bool onNav(Dir d) { return false; }  // true if consumed (sliders)
  virtual void onPointer(const PointerEvent& e) {}
  virtual void activate() { if (onActivate) onActivate(); }
  // Focus moved to `descendant`: scroll it into view (scrolling containers).
  virtual void revealChild(Node* descendant) {}
  // Pointer scroll over this node (wheel); true if consumed.
  virtual bool scrollBy(Vec2 delta) { return false; }
  // Finger scrolling (press and drag): true if this node scrolls along the
  // axis and has room to. A drag sends `dragScroll` deltas in scroll
  // pixels, then `endDragScroll` with the release speed (px/s).
  virtual bool canScroll(bool horizontal) const { return false; }
  virtual void beginDragScroll() {}
  virtual void dragScroll(float delta) {}
  virtual void endDragScroll(float velocity) {}
  // True for widgets that take a press and its drag themselves (the scrub
  // bar): no click slop, no list scrolling.
  virtual bool wantsDrag() const { return false; }

  virtual void draw(Painter& p);
  // Hooks for containers that clamp their size or shift children (scrolling).
  virtual Vec2 adjustMeasured(Vec2 size) { return size; }
  virtual void afterArrange() {}
  bool animate(float dt);  // recursive, true while anything moves
  void setHovered(bool v) { if (hovered != v) { hovered = v; invalidate(); } }
  void setFocused(bool v, bool shown = true) {
    if (focused != v || focusShown != shown) { focused = v; focusShown = shown; invalidate(); }
  }
  void setPressed(bool v) { if (pressed != v) { pressed = v; invalidate(); } }
  void setVisible(bool v) { if (visible != v) { visible = v; invalidateLayout(); } }
  bool shown() const;  // visible including ancestors

  // Marks the owning panel for redraw / relayout.
  void invalidate();
  void invalidateLayout();
  Node* root();

  // Only meaningful on a root node.
  bool dirty = true;
  bool layoutDirty = true;

 private:
  float pulseTime_ = -1;  // seconds since the pulse started, -1 when none
};

Vec2 measure(Node& n, FontSystem& fonts);
void arrange(Node& n, Rect r);
void layout(Node& root, Rect bounds, FontSystem& fonts);
// Deepest shown, enabled, focusable node whose frame contains p.
Node* hitTest(Node& root, Vec2 p);
// Deepest shown node at p that can scroll along the axis (finger drags).
Node* scrollerAt(Node& root, Vec2 p, bool horizontal);
void collectFocusable(Node& root, std::vector<Node*>& out);

}  // namespace mt::ui
