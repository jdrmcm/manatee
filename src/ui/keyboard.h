// On-screen keyboard and the text field it types into. Keys are ordinary
// focusable nodes, so the stick moves between them and the ray clicks them.
#pragma once

#include <functional>
#include <string>

#include "ui/widgets.h"

namespace mt::ui {

class Key : public Node {
 public:
  Key(std::string label, Icon icon, float w, float h);
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;
  void setLabel(const std::string& l);
  const std::string& label() const { return label_; }
  bool accent = false;  // the Done key
  bool selected = false;  // a toggle that is on (shift)

 private:
  std::string label_;
  Icon icon_;
  ShapedText shaped_;
  bool shapedValid_ = false;
};

class Keyboard : public Node {
 public:
  // Key: letters with a shift key, for API keys and other case-sensitive text.
  enum class Layout { Url, Search, Key };
  explicit Keyboard(Layout layout);
  std::function<void(const std::string&)> onText;
  std::function<void()> onErase, onClear, onDone;
  Node* firstKey() const { return first_; }
  Node* doneKey() const { return done_; }
  // Where Up from the top row goes (buttons above the keyboard).
  void setUpTarget(Node* n);

 private:
  void setShift(bool on);
  Node* first_ = nullptr;
  Node* done_ = nullptr;
  std::vector<Key*> letters_;
  std::vector<Key*> topRow_;
  Key* shiftKey_ = nullptr;
  bool shift_ = false;
};

// Single-line text with a caret at the end.
class TextField : public Node {
 public:
  explicit TextField(std::string placeholder);
  const std::string& text() const { return text_; }
  void setText(const std::string& t);
  void insert(const std::string& s);
  void erase();  // last character (UTF-8 aware)
  std::function<void(const std::string&)> onChange;
  Icon icon = Icon::None;
  bool active = true;  // shows the caret
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;
  bool animateSelf(float dt) override;

 private:
  std::string text_, placeholder_;
  ShapedText shaped_;
  bool shapedValid_ = false;
  static constexpr float kBlinkFor = 5.0f;  // seconds after the last edit
  float blink_ = 0;
  bool caretOn_ = true;
};

}  // namespace mt::ui
