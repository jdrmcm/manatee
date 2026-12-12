#include "ui/panel.h"

#include <cmath>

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

void PointerRouter::setHover(Node* n) {
  if (n == hovered_) return;
  if (hovered_) hovered_->setHovered(false);
  hovered_ = n;
  if (hovered_) hovered_->setHovered(true);
}

void PointerRouter::update(Node* root, Node* hit, Vec2 pos, bool down, bool beyondSlop, double now) {
  bool pressEdge = down && !wasDown_;
  bool releaseEdge = !down && wasDown_;
  wasDown_ = down;
  float dt = float(now - lastTime_);
  lastTime_ = now;

  if (pressEdge) {
    pressPos_ = lastPos_ = pos;
    dragged_ = unclaimed_ = false;
    scroller_ = nullptr;
    velocity_ = 0;
    pressed_ = hit;
    direct_ = hit && hit->wantsDrag();
    if (pressed_) {
      pressed_->setPressed(true);
      if (direct_) pressed_->onPointer({PointerEvent::Down, pos});
    }
    setHover(hit);
    return;
  }

  if (down) {
    if (direct_ && pressed_) {
      pressed_->onPointer({PointerEvent::Move, pos});
      setHover(hit == pressed_ ? hit : nullptr);
      return;
    }
    if (!dragged_ && beyondSlop) {
      // The drag starts: scroll what is under the press, along the axis it
      // first moved in. A press turned into a drag never clicks.
      dragged_ = true;
      Vec2 d = pos - pressPos_;
      horizontal_ = std::fabs(d.x) > std::fabs(d.y);
      if (pressed_) pressed_->setPressed(false);
      pressed_ = nullptr;
      setHover(nullptr);
      if (root) scroller_ = scrollerAt(*root, pressPos_, horizontal_);
      if (scroller_) {
        scroller_->beginDragScroll();
        float delta = horizontal_ ? pressPos_.x - pos.x : pressPos_.y - pos.y;
        scroller_->dragScroll(delta);
      } else if (root && !scrollerAt(*root, pressPos_, !horizontal_)) {
        // Nothing here scrolls either way: the app may take the drag.
        unclaimed_ = true;
      }
      lastPos_ = pos;
      return;
    }
    if (scroller_) {
      float delta = horizontal_ ? lastPos_.x - pos.x : lastPos_.y - pos.y;
      scroller_->dragScroll(delta);
      if (dt > 1e-4f) {
        float k = 1 - std::exp(-dt / 0.05f);
        velocity_ += (delta / dt - velocity_) * k;
      }
    }
    if (pressed_) pressed_->setPressed(hit == pressed_);
    lastPos_ = pos;
    return;
  }

  if (releaseEdge) {
    if (scroller_) {
      // Coast at the speed of the last moments; a pointer that stopped
      // before release has let the speed decay already.
      scroller_->endDragScroll(velocity_);
      scroller_ = nullptr;
    }
    if (pressed_) {
      Node* n = pressed_;
      pressed_ = nullptr;
      n->setPressed(false);
      if (direct_) n->onPointer({PointerEvent::Up, pos});
      if (hit == n && onClick) {
        // The click may delete the node (a list that rebuilds itself).
        clicked_ = n;
        onClick(n);
        if (!clicked_) hit = nullptr;
        clicked_ = nullptr;
      }
    }
    direct_ = dragged_ = unclaimed_ = false;
  }

  setHover(hit);
  if (hovered_) hovered_->onPointer({PointerEvent::Move, pos});
}

void PointerRouter::cancel() {
  setHover(nullptr);
  if (pressed_) {
    pressed_->setPressed(false);
    if (direct_) pressed_->onPointer({PointerEvent::Cancel, {}});
  }
  if (scroller_) scroller_->endDragScroll(0);
  pressed_ = scroller_ = nullptr;
  wasDown_ = direct_ = dragged_ = unclaimed_ = false;
}

void PointerRouter::forgetWithin(Node* subtree) {
  auto inside = [&](Node* n) {
    for (; n; n = n->parent)
      if (n == subtree) return true;
    return false;
  };
  if (inside(hovered_)) hovered_ = nullptr;
  if (inside(pressed_)) pressed_ = nullptr;
  if (inside(scroller_)) scroller_ = nullptr;
}

}  // namespace mt::ui
