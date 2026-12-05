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

// Tracks one pointer over UI: hover, press, click and drag events. Click
// fires on release over the node that took the press.
class PointerRouter : public NodeObserver {
 public:
  PointerRouter() { addNodeObserver(this); }
  ~PointerRouter() { removeNodeObserver(this); }
  PointerRouter(const PointerRouter&) = delete;
  PointerRouter& operator=(const PointerRouter&) = delete;
  void nodeDestroyed(Node* n) override {
    if (hovered_ == n) hovered_ = nullptr;
    if (pressed_ == n) pressed_ = nullptr;
  }
  // `hit` is the node under the pointer (or null); `pos` in that panel's pixels.
  void update(Node* hit, Vec2 pos, bool selectDown);
  void cancel();
  Node* hovered() const { return hovered_; }
  Node* pressed() const { return pressed_; }
  // Called with the node when a click lands.
  std::function<void(Node*)> onClick;
  // Called with the node when the pointer starts hovering it.
  std::function<void(Node*)> onHover;
  // Forget nodes under `subtree` before they get deleted.
  void forgetWithin(Node* subtree);

 private:
  Node* hovered_ = nullptr;
  Node* pressed_ = nullptr;
  bool wasDown_ = false;
};

}  // namespace mt::ui
