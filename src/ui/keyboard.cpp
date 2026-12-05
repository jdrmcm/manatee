#include "ui/keyboard.h"

#include <cctype>
#include <cstring>
#include <cmath>

namespace mt::ui {

namespace {
constexpr float kKeyH = 68, kGap = 10;
}

Key::Key(std::string label, Icon icon, float w, float h) : label_(std::move(label)), icon_(icon) {
  focusable = true;
  width = w;
  height = h;
}

void Key::setLabel(const std::string& l) {
  if (l == label_) return;
  label_ = l;
  shapedValid_ = false;
  // The label is shaped in measureContent, so a new one needs a layout pass.
  invalidateLayout();
}

Vec2 Key::measureContent(FontSystem& fonts) {
  if (!shapedValid_ && !label_.empty()) {
    shaped_ = fonts.shape(label_, label_.size() > 2 ? 24 : 30, FontWeight::Medium);
    shapedValid_ = true;
  }
  return {width, height};
}

void Key::drawSelf(Painter& p) {
  const Theme& th = theme();
  float f = focusAnim, h = hoverAnim, pr = pressAnim;
  float scale = 1.0f + 0.08f * f - 0.06f * pr;
  Vec2 c = frame.center();
  Rect r{c.x - frame.w * 0.5f * scale, c.y - frame.h * 0.5f * scale, frame.w * scale, frame.h * scale};
  Color base = accent ? th.accent.withAlpha(0.9f) : selected ? Color::hex(0xFFFFFF3D) : Color::hex(0xFFFFFF14);
  Color bg = mix(base, Color::hex(0xFFFFFF26), h * (1 - f));
  p.rect(r, 14, bg);
  if (f > 0.001f) {
    p.shadow(r.offset(0, 4), 14, 16, th.shadow.withAlpha(f * 0.8f));
    p.rect(r, 14, th.focus.withAlpha(f * f * f));
  }
  Color fg = mix(accent ? th.textOnFocus : th.text, th.textOnFocus, f);
  if (icon_ != Icon::None && label_.empty()) {
    drawIcon(p, icon_, c, 30 * scale, fg);
  } else if (!label_.empty()) {
    float baseline = c.y + (shaped_.ascender + shaped_.descender) * 0.5f;
    p.text(shaped_, {std::round(c.x - shaped_.width * 0.5f), std::round(baseline)}, fg);
  }
}

Keyboard::Keyboard(Layout layout, std::vector<std::string> shortcuts, float unit) {
  axis = Axis::Column;
  const float g = unit >= 80 ? kGap : 8;
  const float h = unit >= 80 ? kKeyH : 62;
  gap = g;
  align = Align::Start;
  auto width = [&](float units) { return units * unit - g; };
  auto newRow = [&] {
    Node* r = add<Node>();
    r->axis = Axis::Row;
    r->gap = g;
    return r;
  };
  bool top = true;
  float stripEnd = 0;  // where the shortcut strip ends, in units
  if (!shortcuts.empty()) {
    Node* strip = newRow();
    for (const std::string& t : shortcuts) {
      float w = t.size() > 5 ? 2.25f : 1.75f;
      Key* k = strip->add<Key>(t, Icon::None, width(w), h);
      k->onActivate = [this, t] { if (onText) onText(t); };
      topRow_.push_back(k);
      stripEnd += w;
    }
    top = false;
  }
  float x0 = 0;  // number row: keys with nothing of the strip above them go up too
  // Character keys: what they type, plain and with Shift.
  Node* numberRow = nullptr;
  auto chars = [&](Node* row, const char* normal, const char* shifted, float units = 1) {
    size_t n = std::strlen(normal);
    for (size_t i = 0; i < n; ++i) {
      CharKey c;
      c.normal = std::string(1, normal[i]);
      c.shifted = std::string(1, shifted[i]);
      c.key = row->add<Key>(c.normal, Icon::None, width(units), h);
      size_t index = chars_.size();
      c.key->onActivate = [this, index] { type(chars_[index]); };
      chars_.push_back(c);
      if (!first_) first_ = c.key;
      if (top || (row == numberRow && x0 >= stripEnd)) topRow_.push_back(c.key);
      if (row == numberRow) x0 += units;
    }
  };
  auto special = [&](Node* row, const std::string& label, Icon icon, float units, std::function<void()> fn) {
    Key* k = row->add<Key>(label, icon, width(units), h);
    k->onActivate = std::move(fn);
    return k;
  };

  Node* r0 = newRow();
  numberRow = r0;
  chars(r0, "1234567890-=", "!@#$%^&*()_+");
  Key* bksp = special(r0, "", Icon::Erase, 3.0f, [this] { if (onErase) onErase(); });
  if (top || x0 >= stripEnd) topRow_.push_back(bksp);

  // The letter rows step right as on a real keyboard: Tab's width before q,
  // Caps before a, Shift before z.
  Node* r1 = newRow();
  Node* tabGap = r1->add<Node>();
  tabGap->width = width(1.5f);
  tabGap->height = h;
  chars(r1, "qwertyuiop[]", "QWERTYUIOP{}");
  chars(r1, "\\", "|", 1.5f);

  Node* r2 = newRow();
  caps_key_ = special(r2, "Caps", Icon::None, 1.75f, [this] {
    caps_ = !caps_;
    shift_ = false;
    relabel();
  });
  chars(r2, "asdfghjkl;'", "ASDFGHJKL:\"");
  done_ = special(r2, layout == Layout::Search ? "Done" : "Next", Icon::None, 2.25f, [this] { if (onDone) onDone(); });
  static_cast<Key*>(done_)->accent = true;

  Node* r3 = newRow();
  auto toggleShift = [this] {
    if (caps_) {
      caps_ = false;
      shift_ = false;
    } else {
      shift_ = !shift_;
    }
    relabel();
  };
  shiftL_ = special(r3, "", Icon::Up, 2.25f, toggleShift);
  chars(r3, "zxcvbnm,./", "ZXCVBNM<>?");
  shiftR_ = special(r3, "", Icon::Up, 2.75f, toggleShift);

  letterRows_ = {r0, r1, r2, r3};

  // The number pad takes the place of the four key rows: big digits with
  // the marks an address needs. It is as tall as the rows it replaces.
  pad_ = add<Node>();
  pad_->axis = Axis::Column;
  pad_->gap = g;
  const char* padRows[4][4] = {{"1", "2", "3", ""}, {"4", "5", "6", "."}, {"7", "8", "9", ":"}, {"/", "0", "-", ""}};
  for (int r = 0; r < 4; ++r) {
    Node* row = pad_->add<Node>();
    row->axis = Axis::Row;
    row->gap = g;
    Node* lead = row->add<Node>();
    lead->width = width(3.0f);
    lead->height = h;
    for (int c = 0; c < 4; ++c) {
      std::string t = padRows[r][c];
      Key* k;
      if (r == 0 && c == 3) {
        k = special(row, "", Icon::Erase, 2.25f, [this] { if (onErase) onErase(); });
      } else if (r == 3 && c == 3) {
        k = special(row, layout == Layout::Search ? "Done" : "Next", Icon::None, 2.25f, [this] { if (onDone) onDone(); });
        k->accent = true;
      } else {
        k = special(row, t, Icon::None, 2.25f, [this, t] { if (onText) onText(t); });
      }
      if (r == 0) padTop_.push_back(k);
    }
  }
  pad_->setVisible(false);

  Node* r4 = newRow();
  page_ = special(r4, "123", Icon::None, 2.25f, [this] {
    pad_on_ = !pad_on_;
    for (Node* row : letterRows_) row->setVisible(!pad_on_);
    pad_->setVisible(pad_on_);
    page_->setLabel(pad_on_ ? "ABC" : "123");
  });
  special(r4, "", Icon::Space, 10.5f, [this] { if (onText) onText(" "); });
  special(r4, "Clear", Icon::None, 2.25f, [this] { if (onClear) onClear(); });
  if (!first_) first_ = chars_.front().key;
}

void Keyboard::type(const CharKey& k) {
  if (!onText) return;
  onText(shifted() ? k.shifted : k.normal);
  // Shift lasts one character; Caps stays.
  if (shift_) {
    shift_ = false;
    relabel();
  }
}

void Keyboard::relabel() {
  for (auto& c : chars_) c.key->setLabel(shifted() ? c.shifted : c.normal);
  for (Key* k : {shiftL_, shiftR_}) {
    k->selected = shifted();
    k->invalidate();
  }
  caps_key_->selected = caps_;
  caps_key_->invalidate();
}

void Keyboard::setUpTarget(Node* n) {
  for (Key* k : topRow_) k->navNext[int(Dir::Up)] = n;
  for (Key* k : padTop_) k->navNext[int(Dir::Up)] = n;
}

TextField::TextField(std::string placeholder) : placeholder_(std::move(placeholder)) {}

void TextField::setText(const std::string& t) {
  if (t == text_) return;
  text_ = t;
  shapedValid_ = false;
  blink_ = 0;
  invalidate();
  if (onChange) onChange(text_);
}

void TextField::insert(const std::string& s) { setText(text_ + s); }

void TextField::erase() {
  if (text_.empty()) return;
  size_t n = text_.size() - 1;
  while (n > 0 && (static_cast<unsigned char>(text_[n]) & 0xC0) == 0x80) --n;
  setText(text_.substr(0, n));
}

Vec2 TextField::measureContent(FontSystem&) { return {width > 0 ? width : 600, 84}; }

bool TextField::animateSelf(float dt) {
  if (!active) return false;
  // Blink for a few seconds after typing, then stay lit: an idle screen
  // should cost nothing.
  if (blink_ >= kBlinkFor) {
    if (!caretOn_) {
      caretOn_ = true;
      invalidate();
    }
    return false;
  }
  blink_ += dt;
  bool on = std::fmod(blink_, 1.1f) < 0.65f;
  if (on != caretOn_) {
    caretOn_ = on;
    invalidate();
  }
  return true;
}

void TextField::drawSelf(Painter& p) {
  const Theme& th = theme();
  p.rect(frame, 18, Color::hex(0xFFFFFF12));
  // Focusable fields (more than one on a page): focus is the solid white
  // ring, as on buttons; the field the keyboard types into is brighter.
  Color ring = focused ? th.text : hovered ? Color::hex(0xFFFFFF66) : active ? Color::hex(0xFFFFFF40) : Color::hex(0xFFFFFF1A);
  p.stroke(frame, 18, focused ? 3 : 2, ring);
  float x = frame.x + 28;
  if (icon != Icon::None) {
    drawIcon(p, icon, {x + 14, frame.center().y}, 30, th.textDim);
    x += 48;
  }
  bool empty = text_.empty();
  if (!shapedValid_) {
    shaped_ = p.fonts().shape(empty ? placeholder_ : text_, 34, FontWeight::Medium);
    shapedValid_ = true;
  }
  float avail = frame.right() - 28 - x;
  // Long text: show its end, clipped at the left.
  float tx = shaped_.width > avail && !empty ? x + avail - shaped_.width : x;
  float baseline = frame.center().y + (shaped_.ascender + shaped_.descender) * 0.5f;
  p.pushClip({x, frame.y, avail + 4, frame.h});
  p.text(shaped_, {std::round(tx), std::round(baseline)}, empty ? th.textDim : th.text);
  p.popClip();
  if (active && caretOn_) {
    float cx = empty ? x : std::min(tx + shaped_.width + 3, x + avail + 2);
    p.rect({cx, frame.center().y - 22, 3, 44}, 1.5f, th.accent);
  }
}

}  // namespace mt::ui
