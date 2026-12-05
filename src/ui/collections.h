// Virtualised collections: a horizontal row of cards, or a vertical grid.
// Only items near the visible range exist as nodes; nodes that scroll out
// get rebound to items scrolling in. The focused item always stays built.
#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "ui/node.h"

namespace mt::ui {

class VirtualList : public Node {
 public:
  // `columns` 0: one horizontal row. `columns` >= 1: a vertical grid.
  VirtualList(Vec2 itemSize, float gap, int columns = 0);

  // Makes an empty item node; `bind` fills it for an index.
  std::function<std::unique_ptr<Node>()> create;
  std::function<void(Node* node, int index)> bind;
  // Called when the built range changes: first and last index built.
  std::function<void(int first, int last)> onRange;

  // Changes the item count. Built nodes stay (so focus stays put) and are
  // bound again.
  void setCount(int n);
  int count() const { return count_; }
  // Binds every built node again (data changed in place).
  void rebindAll();
  int indexOf(const Node* n) const;
  Node* built(int index) const;
  int focusedIndex() const { return focusIndex_; }
  // Scrolls so `index` shows; `snap` skips the animation.
  void scrollToIndex(int index, bool snap = false);

  Vec2 itemSize;
  float gap;
  int columns;
  // Padding gives room around items for focus growth and shadows; the
  // first item starts at padding.l, padding.t.
  // Space kept between the focused item and the viewport edge.
  float revealMargin = 60;
  Smoothed scroll{0, 0.11f};
  int margin = 2;  // items (or grid rows) built beyond the visible range

  Vec2 measureContent(FontSystem& fonts) override;
  void afterArrange() override;
  bool animateSelf(float dt) override;
  void draw(Painter& p) override;
  void revealChild(Node* d) override;
  bool scrollBy(Vec2 delta) override;
  bool canScroll(bool h) const override { return h == horizontal() && maxScroll() > 0; }
  void beginDragScroll() override { drag_.begin(scroll); }
  void dragScroll(float d) override;
  void endDragScroll(float v) override { drag_.release(scroll, v, maxScroll()); }
  bool horizontal() const { return columns == 0; }
  float contentLength() const;  // along the scroll axis
  float viewLength() const;
  float maxScroll() const;

 private:
  DragScroll drag_;
  Rect itemRect(int index) const;  // before scrolling, relative to the content origin
  void syncBuilt();
  struct Built {
    int index;
    Node* node;
  };
  std::vector<Built> built_;
  int count_ = 0;
  int focusIndex_ = -1;
  int rangeFirst_ = -1, rangeLast_ = -1;
};

}  // namespace mt::ui
