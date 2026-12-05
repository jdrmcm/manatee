#include "ui/keyboard.h"

#include <cctype>
#include <cmath>

namespace mt::ui {

namespace {
constexpr float kKey = 76, kKeyH = 68, kGap = 10;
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
  invalidate();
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

Keyboard::Keyboard(Layout layout) {
  axis = Axis::Column;
  gap = kGap;
  align = Align::Center;
  const char* rows[4];
  if (layout == Layout::Url) {
    rows[0] = "1234567890";
    rows[1] = "qwertyuiop";
    rows[2] = "asdfghjkl:";
    rows[3] = "zxcvbnm.-/";
  } else if (layout == Layout::Key) {
    rows[0] = "1234567890";
    rows[1] = "qwertyuiop";
    rows[2] = "asdfghjkl=";
    rows[3] = "zxcvbnm+/-";
  } else {
    rows[0] = "1234567890";
    rows[1] = "qwertyuiop";
    rows[2] = "asdfghjkl'";
    rows[3] = "zxcvbnm,.-";
  }
  for (int r = 0; r < 4; ++r) {
    Node* row = add<Node>();
    row->axis = Axis::Row;
    row->gap = kGap;
    for (const char* c = rows[r]; *c; ++c) {
      std::string s(1, *c);
      Key* k = row->add<Key>(s, Icon::None, kKey, kKeyH);
      if (*c >= 'a' && *c <= 'z') {
        letters_.push_back(k);
        // Letters type what they show (upper case while shift is on).
        k->onActivate = [this, k] { if (onText) onText(k->label()); };
      } else {
        k->onActivate = [this, s] { if (onText) onText(s); };
      }
      if (!first_) first_ = k;
      if (r == 0) topRow_.push_back(k);
    }
  }
  Node* row = add<Node>();
  row->axis = Axis::Row;
  row->gap = kGap;
  auto special = [&](const std::string& label, Icon icon, int units, std::function<void()> fn) {
    float w = kKey * units + kGap * (units - 1);
    Key* k = row->add<Key>(label, icon, w, kKeyH);
    k->onActivate = std::move(fn);
    return k;
  };
  if (layout == Layout::Url) {
    special("http://", Icon::None, 2, [this] { if (onText) onText("http://"); });
    special("https://", Icon::None, 2, [this] { if (onText) onText("https://"); });
    special(":8096", Icon::None, 2, [this] { if (onText) onText(":8096"); });
    special("", Icon::Erase, 2, [this] { if (onErase) onErase(); });
    Key* d = special("Next", Icon::None, 2, [this] { if (onDone) onDone(); });
    d->accent = true;
    done_ = d;
  } else if (layout == Layout::Key) {
    shiftKey_ = special("Shift", Icon::Up, 2, [this] { setShift(!shift_); });
    special("", Icon::Erase, 2, [this] { if (onErase) onErase(); });
    special("Clear", Icon::None, 2, [this] { if (onClear) onClear(); });
    special("", Icon::Space, 2, [this] { if (onText) onText(" "); });
    Key* d = special("Next", Icon::None, 2, [this] { if (onDone) onDone(); });
    d->accent = true;
    done_ = d;
  } else {
    special("", Icon::Space, 4, [this] { if (onText) onText(" "); });
    special("", Icon::Erase, 2, [this] { if (onErase) onErase(); });
    special("Clear", Icon::None, 2, [this] { if (onClear) onClear(); });
    Key* d = special("Done", Icon::None, 2, [this] { if (onDone) onDone(); });
    d->accent = true;
    done_ = d;
  }
}

void Keyboard::setUpTarget(Node* n) {
  for (Key* k : topRow_) k->navNext[int(Dir::Up)] = n;
}

void Keyboard::setShift(bool on) {
  shift_ = on;
  if (shiftKey_) {
    shiftKey_->selected = on;
    shiftKey_->invalidate();
  }
  for (Key* k : letters_) {
    std::string l = k->label();
    l[0] = char(on ? std::toupper(static_cast<unsigned char>(l[0])) : std::tolower(static_cast<unsigned char>(l[0])));
    k->setLabel(l);
  }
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
  p.stroke(frame, 18, 2, active ? Color::hex(0xFFFFFF40) : Color::hex(0xFFFFFF1A));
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
