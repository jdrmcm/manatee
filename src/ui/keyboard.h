// On-screen keyboard and the text field it types into. Keys are ordinary
// focusable nodes, so the stick moves between them and the ray clicks them.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "ui/widgets.h"

namespace mt::ui {

// What a key does decides how it looks: characters are the brightest
// keys, actions (Shift, Backspace, Caps, the page switch, Space, Clear)
// sit back, shortcuts are pills, and Enter carries the accent.
enum class KeyRole { Char, Action, Shortcut, Confirm };

class Key : public Node {
 public:
  Key(std::string label, Icon icon, float w, float h, KeyRole role = KeyRole::Char);
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;
  void setLabel(const std::string& l);
  const std::string& label() const { return label_; }
  KeyRole role;
  bool selected = false;  // a toggle that is on (Shift, Caps)

 private:
  std::string label_;
  Icon icon_;
  ShapedText shaped_;
  bool shapedValid_ = false;
};

// One standard QWERTY layout for every text field, as on the SteamOS
// keyboard: number row, staggered letter rows, Backspace top right, Enter on
// the right, Shift on both sides, Caps, a wide space bar and a number pad
// page for addresses.
// Shortcuts for the field (http://, :8096) sit in a strip above the keys and
// move none of them.
class Keyboard : public Node {
 public:
  static constexpr float kTrayPad = 14;  // the tray's margin around the keys
  // Only the Enter label differs: Next for addresses and keys, Done for
  // search.
  enum class Layout { Url, Search, Key };
  // `unit`: the pitch of one key in pixels (key plus gap); the keyboard is
  // 15 units wide.
  explicit Keyboard(Layout layout, std::vector<std::string> shortcuts = {}, float unit = 86);
  std::function<void(const std::string&)> onText;
  std::function<void()> onErase, onClear, onDone;
  Node* firstKey() const { return first_; }
  Node* doneKey() const { return done_; }
  // Where Up from the top row goes (buttons above the keyboard).
  void setUpTarget(Node* n);
  bool shifted() const { return shift_ || caps_; }
  bool numberPad() const { return pad_on_; }
  void drawSelf(Painter& p) override;

 private:
  struct CharKey {
    Key* key;
    std::string normal, shifted;
  };
  void type(const CharKey& k);
  void relabel();
  Node* first_ = nullptr;
  Node* done_ = nullptr;
  std::vector<CharKey> chars_;
  std::vector<Key*> topRow_, padTop_;
  std::vector<Node*> letterRows_;
  Node* pad_ = nullptr;
  Key *shiftL_ = nullptr, *shiftR_ = nullptr, *caps_key_ = nullptr, *page_ = nullptr;
  bool shift_ = false, caps_ = false, pad_on_ = false;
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
