// A UI tree with a fixed pixel size, drawn into a texture that the app shows
// as a quad layer. It redraws only when something in it changed.
#pragma once

#include "ui/node.h"

namespace mt::ui {

class Panel {
 public:
  Panel(int w, int h) : width(w), height(h) {}
  Node root;
  int width, height;

  // Lays out and animates. Returns true if the texture needs a redraw.
  bool update(float dt, FontSystem& fonts);
  void render(Painter& p);  // into the bound target, clears first
  void setOpacity(float a) { if (a != opacity_) { opacity_ = a; root.dirty = true; } }
  float opacity() const { return opacity_; }
  bool animating() const { return animating_; }

 private:
  float opacity_ = 1;
  bool animating_ = false;
};

// Tracks one pointer over UI: hover, press, click and finger scrolling.
// A press that moves past the slop (the app decides, by angle) before
// release scrolls the list under it along the axis it first moved in, and
// never clicks. A press released within the slop clicks the node that took
// it. Widgets that want drags (the scrub bar) get the press and its moves
// directly.
class PointerRouter : public NodeObserver {
 public:
  PointerRouter() { addNodeObserver(this); }
  ~PointerRouter() { removeNodeObserver(this); }
  PointerRouter(const PointerRouter&) = delete;
  PointerRouter& operator=(const PointerRouter&) = delete;
  void nodeDestroyed(Node* n) override {
    if (hovered_ == n) hovered_ = nullptr;
    if (pressed_ == n) pressed_ = nullptr;
    if (scroller_ == n) scroller_ = nullptr;
    if (clicked_ == n) clicked_ = nullptr;
  }
  // `root` is the tree under the pointer, `hit` the node under it (or
  // null), `pos` in that tree's pixels. `beyondSlop`: the pointer has moved
  // too far since the press for a click.
  void update(Node* root, Node* hit, Vec2 pos, bool selectDown, bool beyondSlop, double now);
  void cancel();
  Node* hovered() const { return hovered_; }
  Node* pressed() const { return pressed_; }
  // Select is down (on anything, background included).
  bool down() const { return wasDown_; }
  // A finger scroll is under way.
  bool scrolling() const { return scroller_ != nullptr; }
  // The press moved past the slop with nothing to scroll under it: the
  // app may use the drag (move the screen). Cleared by cancel().
  bool unclaimedDrag() const { return unclaimed_; }
  // Called with the node when a click lands.
  std::function<void(Node*)> onClick;
  // Forget nodes under `subtree` before they get deleted.
  void forgetWithin(Node* subtree);

 private:
  void setHover(Node* n);
  Node* hovered_ = nullptr;
  Node* pressed_ = nullptr;
  Node* scroller_ = nullptr;
  Node* clicked_ = nullptr;  // during onClick, until it is deleted
  bool wasDown_ = false;
  bool direct_ = false;     // the pressed widget takes the drag itself
  bool dragged_ = false;    // moved past the slop since the press
  bool unclaimed_ = false;
  bool horizontal_ = false;
  Vec2 pressPos_, lastPos_;
  double lastTime_ = 0;
  float velocity_ = 0;      // scroll px/s, smoothed
};

}  // namespace mt::ui
