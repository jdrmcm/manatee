#include "ui/panel.h"

namespace mt::ui {

bool Panel::update(float dt, FontSystem& fonts) {
  if (root.layoutDirty) layout(root, {0, 0, float(width), float(height)}, fonts);
  animating_ = root.animate(dt);
  if (root.layoutDirty) layout(root, {0, 0, float(width), float(height)}, fonts);
  if (animating_) root.dirty = true;
  return root.dirty;
}

void Panel::render(Painter& p) {
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  p.begin(width, height);
  p.pushOpacity(opacity_);
  root.draw(p);
  p.popOpacity();
  p.end();
  root.dirty = false;
}

void PointerRouter::update(Node* hit, Vec2 pos, bool down) {
  if (hit != hovered_) {
    if (hovered_) hovered_->setHovered(false);
    hovered_ = hit;
    if (hovered_) {
      hovered_->setHovered(true);
      if (onHover) onHover(hovered_);
    }
  }
  bool pressEdge = down && !wasDown_;
  bool releaseEdge = !down && wasDown_;
  wasDown_ = down;
  if (pressEdge && hit) {
    pressed_ = hit;
    pressed_->setPressed(true);
    pressed_->onPointer({PointerEvent::Down, pos});
  } else if (pressed_ && down) {
    pressed_->setPressed(hit == pressed_);
    pressed_->onPointer({PointerEvent::Move, pos});
  } else if (pressed_ && releaseEdge) {
    Node* n = pressed_;
    pressed_ = nullptr;
    n->setPressed(false);
    n->onPointer({PointerEvent::Up, pos});
    if (hit == n && onClick) onClick(n);
  } else if (hovered_ && !down) {
    hovered_->onPointer({PointerEvent::Move, pos});
  }
}

void PointerRouter::cancel() {
  if (hovered_) hovered_->setHovered(false);
  if (pressed_) {
    pressed_->setPressed(false);
    pressed_->onPointer({PointerEvent::Cancel, {}});
  }
  hovered_ = pressed_ = nullptr;
}

void PointerRouter::forgetWithin(Node* subtree) {
  auto inside = [&](Node* n) {
    for (; n; n = n->parent)
      if (n == subtree) return true;
    return false;
  };
  if (inside(hovered_)) hovered_ = nullptr;
  if (inside(pressed_)) pressed_ = nullptr;
}

}  // namespace mt::ui
