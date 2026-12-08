#include "ui/collections.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cmath>

namespace mt::ui {

VirtualList::VirtualList(Vec2 size, float g, int cols) : itemSize(size), gap(g), columns(cols) {}

Vec2 VirtualList::measureContent(FontSystem&) {
  if (horizontal()) return {itemSize.x, itemSize.y};
  return {columns * itemSize.x + (columns - 1) * gap, itemSize.y};
}

float VirtualList::contentLength() const {
  if (count_ <= 0) return 0;
  if (horizontal()) return count_ * itemSize.x + (count_ - 1) * gap;
  int rows = (count_ + columns - 1) / columns;
  return rows * itemSize.y + (rows - 1) * gap;
}

float VirtualList::viewLength() const {
  if (horizontal()) return frame.w > 0 ? frame.w : std::max(width, 0.f);
  return frame.h > 0 ? frame.h : std::max(height, 0.f);
}

Rect VirtualList::itemRect(int i) const {
  if (horizontal()) return {i * (itemSize.x + gap), 0, itemSize.x, itemSize.y};
  int col = i % columns, row = i / columns;
  return {col * (itemSize.x + gap), row * (itemSize.y + gap), itemSize.x, itemSize.y};
}

int VirtualList::indexOf(const Node* n) const {
  for (auto& b : built_)
    if (b.node == n) return b.index;
  return -1;
}

Node* VirtualList::built(int index) const {
  for (auto& b : built_)
    if (b.index == index) return b.node;
  return nullptr;
}

void VirtualList::setCount(int n) {
  count_ = std::max(0, n);
  if (focusIndex_ >= count_) focusIndex_ = count_ - 1;
  // Keep nodes, drop the ones past the end (unless focused: rebind it to
  // the last item instead, so focus survives).
  for (auto& b : built_)
    if (b.index >= count_) b.index = -1;
  syncBuilt();
  rebindAll();
  invalidateLayout();
}

void VirtualList::rebindAll() {
  if (!bind) return;
  for (auto& b : built_)
    if (b.index >= 0) bind(b.node, b.index);
  invalidateLayout();
}

void VirtualList::syncBuilt() {
  float view = viewLength();
  float lead = horizontal() ? padding.l : padding.t;
  float step = horizontal() ? itemSize.x + gap : itemSize.y + gap;
  int lines = horizontal() ? count_ : (count_ + columns - 1) / std::max(1, columns);
  float lo = std::min(scroll.value, scroll.target) - lead;
  float hi = std::max(scroll.value, scroll.target) + view - lead;
  int first = std::max(0, int(std::floor(lo / step)) - margin);
  int last = std::min(lines - 1, int(std::ceil(hi / step)) + margin);
  if (view <= 0) last = std::min(lines - 1, first + 8);
  int firstIdx = horizontal() ? first : first * columns;
  int lastIdx = horizontal() ? last : std::min(count_ - 1, (last + 1) * columns - 1);
  if (count_ == 0) firstIdx = 0, lastIdx = -1;

  auto needed = [&](int i) { return i >= 0 && ((i >= firstIdx && i <= lastIdx) || i == focusIndex_); };
  bool changed = false;
  std::vector<Node*> spare;
  for (auto it = built_.begin(); it != built_.end();) {
    bool keepFocused = it->node->focused && it->index >= 0;
    if (!needed(it->index) && !keepFocused) {
      spare.push_back(it->node);
      it = built_.erase(it);
    } else {
      ++it;
    }
  }
  auto isBuilt = [&](int i) {
    for (auto& b : built_)
      if (b.index == i) return true;
    return false;
  };
  auto place = [&](int i) {
    if (isBuilt(i)) return;
    Node* n = nullptr;
    if (!spare.empty()) {
      n = spare.back();
      spare.pop_back();
    } else if (create) {
      n = children.emplace_back(create()).get();
      n->parent = this;
    }
    if (!n) return;
    n->setVisible(true);
    built_.push_back({i, n});
    if (bind) bind(n, i);
    changed = true;
  };
  for (int i = firstIdx; i <= lastIdx; ++i) place(i);
  if (focusIndex_ >= 0 && focusIndex_ < count_) place(focusIndex_);
  // Keep a few spares hidden for reuse; destroy the rest.
  for (size_t k = 0; k < spare.size(); ++k) {
    if (k < 4) {
      spare[k]->setVisible(false);
      spare[k]->setFocused(false);
    } else {
      removeChild(spare[k]);
    }
    changed = true;
  }
  if (firstIdx != rangeFirst_ || lastIdx != rangeLast_) {
    rangeFirst_ = firstIdx;
    rangeLast_ = lastIdx;
    if (onRange && lastIdx >= firstIdx) onRange(firstIdx, lastIdx);
  }
  if (changed) invalidateLayout();
}

float VirtualList::maxScroll() const {
  float lead = horizontal() ? padding.l + padding.r : padding.t + padding.b;
  return std::max(0.f, contentLength() + lead - viewLength());
}

void VirtualList::afterArrange() {
  float maxScroll = this->maxScroll();
  // A finger drag may pull past the ends for a moment; the target never
  // stays there.
  if (!drag_.dragging) scroll.target = clampf(scroll.target, 0, maxScroll);
  scroll.value = clampf(scroll.value, -DragScroll::kGive, maxScroll + DragScroll::kGive);
  float s = std::round(scroll.value);
  for (auto& b : built_) {
    Rect r = itemRect(b.index);
    if (horizontal())
      r = r.offset(frame.x + padding.l - s, frame.y + padding.t);
    else
      r = r.offset(frame.x + padding.l, frame.y + padding.t - s);
    arrange(*b.node, r);
  }
}

bool VirtualList::animateSelf(float dt) {
  bool coasting = drag_.step(scroll, dt, maxScroll());
  bool moving = scroll.step(dt) || coasting;
  syncBuilt();
  if (moving) invalidateLayout();
  return moving;
}

void VirtualList::draw(Painter& p) {
  if (!visible) return;
  drawSelf(p);
  // Clip only along the scroll, so cards that grow under the ray keep
  // their edges across it (see ScrollList::draw).
  Rect clip = horizontal() ? Rect{frame.x, frame.y - kClipSlack, frame.w, frame.h + 2 * kClipSlack}
                           : Rect{frame.x - kClipSlack, frame.y, frame.w + 2 * kClipSlack, frame.h};
  p.pushClip(clip);
  Rect view = frame;
  for (auto& b : built_)
    if (b.node->visible && !b.node->focused && b.node->frame.intersects(view)) b.node->draw(p);
  // The focused item draws last so its growth sits over its neighbours.
  for (auto& b : built_)
    if (b.node->focused && b.node->visible) b.node->draw(p);
  p.popClip();
}

void VirtualList::scrollToIndex(int index, bool snap) {
  if (index < 0 || index >= count_) return;
  Rect r = itemRect(index);
  float view = viewLength();
  float lead = horizontal() ? padding.l : padding.t;
  float pos = (horizontal() ? r.x : r.y) + lead;
  float size = horizontal() ? r.w : r.h;
  float t = scroll.target;
  if (pos - t < revealMargin) t = pos - revealMargin;
  if (pos + size - t > view - revealMargin) t = pos + size - (view - revealMargin);
  float maxScroll = std::max(0.f, contentLength() + lead + (horizontal() ? padding.r : padding.b) - view);
  t = clampf(t, 0, maxScroll);
  drag_.stop();
  scroll.set(t);
  if (snap) scroll.snap(t);
  invalidateLayout();
}

void VirtualList::revealChild(Node* d) {
  Node* c = d;
  while (c && c->parent != this) c = c->parent;
  int i = c ? indexOf(c) : -1;
  if (i < 0) return;
  focusIndex_ = i;
  scrollToIndex(i);
}

bool VirtualList::scrollBy(Vec2 delta) {
  float d = horizontal() ? delta.x : delta.y;
  if (d == 0) return false;
  float lead = horizontal() ? padding.l + padding.r : padding.t + padding.b;
  float maxScroll = std::max(0.f, contentLength() + lead - viewLength());
  if (maxScroll <= 0) return false;
  drag_.stop();
  scroll.set(clampf(scroll.target + d, 0, maxScroll));
  invalidateLayout();
  return true;
}

void VirtualList::dragScroll(float d) {
  drag_.drag(scroll, d, maxScroll());
  syncBuilt();
  invalidateLayout();
}

}  // namespace mt::ui
