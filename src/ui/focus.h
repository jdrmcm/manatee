// Directional focus across one or more UI trees. Each tree (usually a panel)
// maps its pixel space into a shared 2D plane, so the stick can move focus
// from the player controls to the quick bar below the screen and back.
#pragma once

#include <vector>

#include "ui/node.h"

namespace mt::ui {

// Index of the best neighbour of rects[current] in direction d, or -1.
int findNeighbor(const std::vector<Rect>& rects, int current, Dir d);

struct FocusScope {
  Node* root = nullptr;
  Vec2 offset;      // where panel pixel (0,0) lands in the shared plane
  float scale = 1;  // shared units per panel pixel
  bool modal = false;  // while shown, focus stays inside this scope
};

class FocusManager : public NodeObserver {
 public:
  FocusManager() { addNodeObserver(this); }
  ~FocusManager() { removeNodeObserver(this); }
  FocusManager(const FocusManager&) = delete;
  FocusManager& operator=(const FocusManager&) = delete;
  void nodeDestroyed(Node* n) override {
    if (focused_ == n) focused_ = nullptr;
  }
  void setScopes(std::vector<FocusScope> scopes) { scopes_ = std::move(scopes); }
  Node* focused() const { return focused_; }
  // `reveal`: scroll it into view (stick and keys). Pointer clicks do not.
  // Focus set from code shows or hides as the last input left it.
  void setFocus(Node* n, bool reveal = true);
  // A pointer click: focuses `n` (null drops focus) without showing it,
  // and hides focus until the stick or keys move it.
  void setPointerFocus(Node* n);
  // Moves focus and shows it. Returns false if there is nowhere to go.
  bool move(Dir d);
  // Shows focus (the stick or keys were used), or hides it.
  void setShown(bool shown);
  bool shown() const { return shown_; }
  // Drops focus if the node went away or got hidden.
  void validate();
  // Call before deleting nodes under `subtree`; clears focus without
  // touching the node if it lives there.
  void forgetWithin(Node* subtree);
  // True if `n` lies inside one of the current scopes and is shown.
  bool reachable(Node* n) const;

 private:
  struct Candidate { Node* node; Rect rect; };
  std::vector<Candidate> candidates() const;

  std::vector<FocusScope> scopes_;
  Node* focused_ = nullptr;
  bool shown_ = true;
};

}  // namespace mt::ui
