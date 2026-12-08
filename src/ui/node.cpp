#include "ui/node.h"

#include <algorithm>

namespace mt::ui {

namespace {
std::vector<NodeObserver*>& observers() {
  static std::vector<NodeObserver*> v;
  return v;
}
}  // namespace

void addNodeObserver(NodeObserver* o) { observers().push_back(o); }
void removeNodeObserver(NodeObserver* o) {
  auto& v = observers();
  v.erase(std::remove(v.begin(), v.end(), o), v.end());
}

Node::~Node() {
  for (NodeObserver* o : observers()) o->nodeDestroyed(this);
}

void Node::removeChild(Node* child) {
  for (auto it = children.begin(); it != children.end(); ++it)
    if (it->get() == child) {
      children.erase(it);
      invalidateLayout();
      return;
    }
}

Vec2 Node::measureContent(FontSystem&) { return {0, 0}; }

void Node::draw(Painter& p) {
  if (!visible) return;
  drawSelf(p);
  for (auto& c : children) c->draw(p);
}

bool Node::animate(float dt) {
  bool moving = false;
  hoverAnim.set(hovered && enabled ? 1.f : 0.f);
  focusAnim.set(focused && focusShown && enabled ? 1.f : 0.f);
  pressAnim.set(pressed ? 1.f : 0.f);
  if (pulseTime_ >= 0) {
    pulseTime_ += dt;
    if (pulseTime_ >= motion::kPulse) pulseTime_ = -1;
    invalidate();
    moving = true;
  }
  moving |= hoverAnim.step(dt);
  moving |= focusAnim.step(dt);
  moving |= pressAnim.step(dt);
  moving |= animateSelf(dt);
  for (auto& c : children)
    if (c->visible) moving |= c->animate(dt);
  return moving;
}

float Node::pressAmount() const {
  float pulse = 0;
  if (pulseTime_ >= 0) {
    float t = pulseTime_;
    pulse = t < motion::kPulseIn ? ease::outCubic(t / motion::kPulseIn)
                                 : 1 - ease::inOutCubic(clampf((t - motion::kPulseIn) / (motion::kPulse - motion::kPulseIn), 0, 1));
  }
  return std::max<float>(pressAnim.value, pulse);
}

bool Node::shown() const {
  for (const Node* n = this; n; n = n->parent)
    if (!n->visible) return false;
  return true;
}

Node* Node::root() {
  Node* n = this;
  while (n->parent) n = n->parent;
  return n;
}

void Node::invalidate() { root()->dirty = true; }
void Node::invalidateLayout() {
  Node* r = root();
  r->dirty = true;
  r->layoutDirty = true;
}

Vec2 measure(Node& n, FontSystem& fonts) {
  if (!n.visible) return n.measured = {0, 0};
  Vec2 content = n.measureContent(fonts);
  float mainSum = 0, crossMax = 0;
  int count = 0;
  for (auto& c : n.children) {
    Vec2 s = measure(*c, fonts);
    if (!c->visible) continue;
    ++count;
    if (n.axis == Axis::Row) {
      mainSum += s.x;
      crossMax = std::max(crossMax, s.y);
    } else if (n.axis == Axis::Column) {
      mainSum += s.y;
      crossMax = std::max(crossMax, s.x);
    } else {
      content.x = std::max(content.x, s.x);
      content.y = std::max(content.y, s.y);
    }
  }
  if (count > 1) mainSum += n.gap * float(count - 1);
  if (n.axis == Axis::Row) {
    content.x = std::max(content.x, mainSum);
    content.y = std::max(content.y, crossMax);
  } else if (n.axis == Axis::Column) {
    content.y = std::max(content.y, mainSum);
    content.x = std::max(content.x, crossMax);
  }
  Vec2 size{content.x + n.padding.l + n.padding.r, content.y + n.padding.t + n.padding.b};
  if (n.width >= 0) size.x = n.width;
  if (n.height >= 0) size.y = n.height;
  return n.measured = n.adjustMeasured(size);
}

static float alignOffset(Align a, float space, float size) {
  switch (a) {
    case Align::Center: return (space - size) * 0.5f;
    case Align::End: return space - size;
    default: return 0;
  }
}

void arrange(Node& n, Rect r) {
  n.frame = r;
  if (!n.visible) return;
  Rect in{r.x + n.padding.l, r.y + n.padding.t, r.w - n.padding.l - n.padding.r,
          r.h - n.padding.t - n.padding.b};
  if (n.axis == Axis::Stack) {
    for (auto& c : n.children) {
      if (!c->visible) continue;
      float w = (n.align == Align::Stretch && c->width < 0) ? in.w : c->measured.x;
      float h = (n.align == Align::Stretch && c->height < 0) ? in.h : c->measured.y;
      float x = in.x + alignOffset(n.justify, in.w, w);
      float y = in.y + alignOffset(n.align, in.h, h);
      arrange(*c, {x, y, w, h});
    }
    n.afterArrange();
    return;
  }
  bool row = n.axis == Axis::Row;
  float mainSpace = row ? in.w : in.h;
  float crossSpace = row ? in.h : in.w;
  float used = 0, growSum = 0;
  int count = 0;
  for (auto& c : n.children) {
    if (!c->visible) continue;
    used += row ? c->measured.x : c->measured.y;
    growSum += c->grow;
    ++count;
  }
  if (count > 1) used += n.gap * float(count - 1);
  float spare = std::max(0.f, mainSpace - used);
  float pos = growSum > 0 ? 0 : alignOffset(n.justify, mainSpace, used);
  for (auto& c : n.children) {
    if (!c->visible) continue;
    float mainSize = (row ? c->measured.x : c->measured.y) + (growSum > 0 ? spare * c->grow / growSum : 0);
    float crossFixed = row ? c->height : c->width;
    float crossSize = (n.align == Align::Stretch && crossFixed < 0) ? crossSpace
                                                                     : (row ? c->measured.y : c->measured.x);
    float cross = alignOffset(n.align, crossSpace, crossSize);
    if (row)
      arrange(*c, {in.x + pos, in.y + cross, mainSize, crossSize});
    else
      arrange(*c, {in.x + cross, in.y + pos, crossSize, mainSize});
    pos += mainSize + n.gap;
  }
  n.afterArrange();
}

void layout(Node& root, Rect bounds, FontSystem& fonts) {
  measure(root, fonts);
  arrange(root, bounds);
  root.layoutDirty = false;
  root.dirty = true;
}

Node* hitTest(Node& n, Vec2 p) {
  if (!n.visible || !n.frame.contains(p)) return nullptr;
  for (auto it = n.children.rbegin(); it != n.children.rend(); ++it)
    if (Node* h = hitTest(**it, p)) return h;
  return (n.focusable && n.enabled) ? &n : nullptr;
}

Node* scrollerAt(Node& n, Vec2 p, bool horizontal) {
  if (!n.visible || !n.frame.contains(p)) return nullptr;
  for (auto it = n.children.rbegin(); it != n.children.rend(); ++it)
    if (Node* s = scrollerAt(**it, p, horizontal)) return s;
  return n.canScroll(horizontal) ? &n : nullptr;
}

void collectFocusable(Node& n, std::vector<Node*>& out) {
  if (!n.visible) return;
  if (n.focusable && n.enabled) out.push_back(&n);
  for (auto& c : n.children) collectFocusable(*c, out);
}

}  // namespace mt::ui
