#include "ui/focus.h"

#include "ui/widgets.h"

#include <cmath>
#include <limits>

namespace mt::ui {

int findNeighbor(const std::vector<Rect>& rects, int current, Dir d) {
  if (current < 0 || current >= int(rects.size())) return rects.empty() ? -1 : 0;
  const Rect& a = rects[current];
  Vec2 ac = a.center();
  int best = -1;
  float bestScore = std::numeric_limits<float>::max();
  for (int i = 0; i < int(rects.size()); ++i) {
    if (i == current) continue;
    const Rect& b = rects[i];
    Vec2 bc = b.center();
    float primary, gap, ortho;
    switch (d) {
      case Dir::Right: primary = bc.x - ac.x; gap = b.x - a.right(); break;
      case Dir::Left: primary = ac.x - bc.x; gap = a.x - b.right(); break;
      case Dir::Down: primary = bc.y - ac.y; gap = b.y - a.bottom(); break;
      default: primary = ac.y - bc.y; gap = a.y - b.bottom(); break;
    }
    if (primary <= 0.01f * std::min(a.w, a.h)) continue;
    bool horizontal = d == Dir::Left || d == Dir::Right;
    // Distance between the rects across the movement axis; 0 if they overlap.
    float lo = horizontal ? std::max(a.y, b.y) : std::max(a.x, b.x);
    float hi = horizontal ? std::min(a.bottom(), b.bottom()) : std::min(a.right(), b.right());
    float overlapGap = std::max(0.f, lo - hi);
    ortho = horizontal ? std::fabs(bc.y - ac.y) : std::fabs(bc.x - ac.x);
    // Outside the beam of the current item, only take items within ~22
    // degrees of the direction, so focus does not jump diagonally.
    if (overlapGap > 0 && ortho > primary * 0.4f) continue;
    // Sideways distance from the current center to the candidate's span: a
    // key right below the center wins over a nearer-centered one beside it
    // (staggered keyboard rows, a wide space bar).
    float spanLo = horizontal ? b.y : b.x, spanHi = horizontal ? b.bottom() : b.right();
    float c = horizontal ? ac.y : ac.x;
    float side = c < spanLo ? spanLo - c : c > spanHi ? c - spanHi : 0.f;
    float score = std::max(gap, 0.f) + primary * 0.1f + overlapGap * 4.0f + side * 0.25f + ortho * 0.02f;
    if (score < bestScore) {
      bestScore = score;
      best = i;
    }
  }
  return best;
}

std::vector<FocusManager::Candidate> FocusManager::candidates() const {
  const FocusScope* modal = nullptr;
  for (auto& s : scopes_)
    if (s.modal && s.root && s.root->shown()) modal = &s;
  std::vector<Candidate> out;
  for (auto& s : scopes_) {
    if (!s.root || !s.root->shown()) continue;
    if (modal && &s != modal) continue;
    std::vector<Node*> nodes;
    collectFocusable(*s.root, nodes);
    for (Node* n : nodes) {
      Rect r = n->frame;
      out.push_back({n, {s.offset.x + r.x * s.scale, s.offset.y + r.y * s.scale, r.w * s.scale, r.h * s.scale}});
    }
  }
  return out;
}

void FocusManager::setShown(bool shown) {
  if (shown == shown_) return;
  shown_ = shown;
  if (focused_) focused_->setFocused(true, shown_);
}

void FocusManager::setPointerFocus(Node* n) {
  setShown(false);
  setFocus(n, false);
}

void FocusManager::setFocus(Node* n, bool reveal) {
  if (n == focused_) return;
  if (focused_) focused_->setFocused(false, shown_);
  focused_ = n;
  if (!focused_) return;
  focused_->setFocused(true, shown_);
  if (!reveal) return;
  for (Node* p = focused_->parent; p; p = p->parent) p->revealChild(focused_);
}

bool FocusManager::move(Dir d) {
  setShown(true);
  if (focused_ && focused_->onNav(d)) return true;
  auto cands = candidates();
  if (cands.empty()) return false;
  int cur = -1;
  for (int i = 0; i < int(cands.size()); ++i)
    if (cands[i].node == focused_) cur = i;
  if (cur < 0) {
    setFocus(cands[0].node);
    return true;
  }
  if (Node* explicitNext = focused_->navNext[int(d)]; explicitNext && reachable(explicitNext)) {
    setFocus(explicitNext);
    return true;
  }
  std::vector<Rect> rects;
  for (auto& c : cands) rects.push_back(c.rect);
  int next = findNeighbor(rects, cur, d);
  if (next < 0) return false;
  setFocus(cands[next].node);
  return true;
}

bool FocusManager::reachable(Node* n) const {
  for (auto& c : candidates())
    if (c.node == n) return true;
  return false;
}

void FocusManager::forgetWithin(Node* subtree) {
  for (Node* n = focused_; n; n = n->parent)
    if (n == subtree) {
      focused_ = nullptr;
      return;
    }
}

void FocusManager::validate() {
  if (focused_ && !reachable(focused_)) setFocus(nullptr);
}

}  // namespace mt::ui
