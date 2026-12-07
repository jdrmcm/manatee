#include "ui/widgets.h"

#include <cmath>
#include <cstdio>

#include "gfx/texture_cache.h"
#include "ui/text.h"

namespace mt::ui {

std::string formatTime(double seconds) {
  if (!(seconds >= 0)) seconds = 0;
  long s = long(seconds);
  char buf[32];
  if (s >= 3600)
    std::snprintf(buf, sizeof buf, "%ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
  else
    std::snprintf(buf, sizeof buf, "%ld:%02ld", s / 60, s % 60);
  return buf;
}

// Icons are drawn from shapes on a 24-unit grid scaled to `size`.
void drawIcon(Painter& p, Icon icon, Vec2 c, float size, Color col) {
  float u = size / 24.0f;
  auto P = [&](float x, float y) { return Vec2{c.x + x * u, c.y + y * u}; };
  float stroke = 2.2f * u;
  switch (icon) {
    case Icon::None: break;
    case Icon::Play:
      p.triangle(P(-6, -8.5f), P(9, 0), P(-6, 8.5f), col, 1.6f * u);
      break;
    case Icon::Pause:
      p.rect({c.x - 7 * u, c.y - 8.5f * u, 4.6f * u, 17 * u}, 1.4f * u, col);
      p.rect({c.x + 2.4f * u, c.y - 8.5f * u, 4.6f * u, 17 * u}, 1.4f * u, col);
      break;
    case Icon::SkipBack:
    case Icon::SkipForward: {
      bool fwd = icon == Icon::SkipForward;
      float s = fwd ? 1.f : -1.f;
      // Open ring with an arrow head at the top.
      p.arc(c, 9.5f * u, stroke, fwd ? -kPi / 2 - 0.35f : -kPi / 2 + 0.35f, kPi * 0.78f, col);
      Vec2 tip = P(s * 2.5f, -9.5f);
      p.triangle(P(s * -1.5f, -13.5f), P(s * 3.5f, -9.5f), P(s * -1.5f, -5.5f), col, 0.6f * u);
      (void)tip;
      ShapedText t = p.fonts().shape("10", int(std::round(9.5f * u)), FontWeight::SemiBold);
      p.text(t, {c.x - t.width * 0.5f, c.y + 3.6f * u}, col);
      break;
    }
    case Icon::Audio: {
      const float hs[5] = {5, 11, 16, 9, 6};
      for (int i = 0; i < 5; ++i) {
        float x = (i - 2) * 4.2f;
        p.rect({c.x + (x - 1.2f) * u, c.y - hs[i] * 0.5f * u, 2.4f * u, hs[i] * u}, 1.2f * u, col);
      }
      break;
    }
    case Icon::Subtitles:
      p.stroke({c.x - 10.5f * u, c.y - 8 * u, 21 * u, 16 * u}, 3.5f * u, stroke * 0.9f, col);
      p.rect({c.x - 6.5f * u, c.y + 0.2f * u, 6 * u, 2.2f * u}, 1.1f * u, col);
      p.rect({c.x + 1.5f * u, c.y + 0.2f * u, 5 * u, 2.2f * u}, 1.1f * u, col);
      p.rect({c.x - 6.5f * u, c.y + 3.6f * u, 13 * u, 2.2f * u}, 1.1f * u, col);
      break;
    case Icon::Seat:
      // Small screen close by, viewer below.
      p.stroke({c.x - 6 * u, c.y - 9 * u, 12 * u, 8 * u}, 1.8f * u, stroke * 0.85f, col);
      p.circle(P(0, 7), 2.6f * u, col);
      break;
    case Icon::Cinema:
      p.stroke({c.x - 11 * u, c.y - 10 * u, 22 * u, 11 * u}, 1.8f * u, stroke * 0.85f, col);
      p.circle(P(0, 7.5f), 2.2f * u, col);
      break;
    case Icon::Bed:
      // Screen overhead, viewer lying below.
      p.stroke({c.x - 8 * u, c.y - 10 * u, 16 * u, 7 * u}, 1.8f * u, stroke * 0.85f, col);
      p.circle(P(-7, 6), 2.3f * u, col);
      p.line(P(-3, 6), P(9, 6), stroke * 1.3f, col);
      p.line(P(-11, 9.5f), P(11, 9.5f), stroke * 0.7f, col.withAlpha(0.6f));
      break;
    case Icon::Curved:
      p.arc(P(0, 14), 18 * u, stroke * 1.1f, kPi / 2, 0.62f, col);
      p.circle(P(0, 6), 2.2f * u, col);
      break;
    case Icon::Flat:
      p.line(P(-10, -4), P(10, -4), stroke * 1.1f, col);
      p.circle(P(0, 6), 2.2f * u, col);
      break;
    case Icon::Recenter:
      p.arc(c, 7.5f * u, stroke, 0, kPi, col);
      p.circle(c, 2.4f * u, col);
      p.line(P(0, -12), P(0, -9.5f), stroke, col);
      p.line(P(0, 12), P(0, 9.5f), stroke, col);
      p.line(P(-12, 0), P(-9.5f, 0), stroke, col);
      p.line(P(12, 0), P(9.5f, 0), stroke, col);
      break;
    case Icon::Check:
      p.line(P(-7, 0.5f), P(-2.5f, 5.5f), stroke * 1.1f, col);
      p.line(P(-2.5f, 5.5f), P(7.5f, -5.5f), stroke * 1.1f, col);
      break;
    case Icon::Minus:
      p.line(P(-7, 0), P(7, 0), stroke, col);
      break;
    case Icon::Plus:
      p.line(P(-7, 0), P(7, 0), stroke, col);
      p.line(P(0, -7), P(0, 7), stroke, col);
      break;
    case Icon::Up:
      p.line(P(-6.5f, 3.5f), P(0, -3), stroke, col);
      p.line(P(0, -3), P(6.5f, 3.5f), stroke, col);
      break;
    case Icon::Down:
      p.line(P(-6.5f, -3), P(0, 3.5f), stroke, col);
      p.line(P(0, 3.5f), P(6.5f, -3), stroke, col);
      break;
    case Icon::Back:
      p.line(P(3, -7), P(-4, 0), stroke, col);
      p.line(P(-4, 0), P(3, 7), stroke, col);
      break;
    case Icon::Move:
      p.rect({c.x - 9 * u, c.y - 1.5f * u, 18 * u, 3 * u}, 1.5f * u, col);
      break;
    case Icon::Search:
      p.arc(P(-2, -2), 6.5f * u, stroke, 0, kPi, col);
      p.line(P(3, 3), P(8.5f, 8.5f), stroke * 1.2f, col);
      break;
    case Icon::Home:
      p.line(P(-9, -1), P(0, -9), stroke, col);
      p.line(P(0, -9), P(9, -1), stroke, col);
      p.stroke({c.x - 6.5f * u, c.y - 3 * u, 13 * u, 12 * u}, 1.5f * u, stroke, col);
      break;
    case Icon::Grid:
      for (int i = 0; i < 4; ++i)
        p.rect({c.x + ((i & 1) ? 1.5f : -8.5f) * u, c.y + ((i & 2) ? 1.5f : -8.5f) * u, 7 * u, 7 * u}, 1.6f * u, col);
      break;
    case Icon::Erase:
      p.line(P(-10, 0), P(-4, -7), stroke, col);
      p.line(P(-10, 0), P(-4, 7), stroke, col);
      p.line(P(-4, -7), P(10, -7), stroke, col);
      p.line(P(-4, 7), P(10, 7), stroke, col);
      p.line(P(10, -7), P(10, 7), stroke, col);
      p.line(P(-1, -3), P(5, 3), stroke * 0.9f, col);
      p.line(P(5, -3), P(-1, 3), stroke * 0.9f, col);
      break;
    case Icon::Space:
      p.line(P(-10, 1), P(-10, 6), stroke, col);
      p.line(P(-10, 6), P(10, 6), stroke, col);
      p.line(P(10, 6), P(10, 1), stroke, col);
      break;
    case Icon::Restart:
      p.arc(c, 8 * u, stroke, kPi * 0.5f + 0.6f, kPi * 0.78f, col);
      p.triangle(P(-11.5f, -7), P(-3.5f, -6.5f), P(-8.5f, 0), col, 0.6f * u);
      break;
    case Icon::Star: {
      Vec2 pts[10];
      for (int i = 0; i < 10; ++i) {
        float a = -kPi / 2 + i * kPi / 5;
        float r = (i % 2 ? 4.2f : 10.f) * u;
        pts[i] = {c.x + std::cos(a) * r, c.y + 1 * u + std::sin(a) * r};
      }
      for (int i = 0; i < 10; i += 2) p.triangle(pts[(i + 9) % 10], pts[i], pts[i + 1], col, 0.3f * u);
      p.circle({c.x, c.y + 1 * u}, 4.6f * u, col);
      break;
    }
    case Icon::Sort:
      p.line(P(-8, -6), P(8, -6), stroke, col);
      p.line(P(-8, 0), P(3, 0), stroke, col);
      p.line(P(-8, 6), P(-2, 6), stroke, col);
      break;
    case Icon::Filter:
      p.triangle(P(-10, -7), P(10, -7), P(0, 3), col, 1.0f * u);
      p.rect({c.x - 1.6f * u, c.y, 3.2f * u, 9 * u}, 1.2f * u, col);
      break;
    case Icon::Close:
      p.line(P(-6.5f, -6.5f), P(6.5f, 6.5f), stroke, col);
      p.line(P(6.5f, -6.5f), P(-6.5f, 6.5f), stroke, col);
      break;
    case Icon::Next:
      p.triangle(P(-8, -8), P(5, 0), P(-8, 8), col, 1.2f * u);
      p.rect({c.x + 6 * u, c.y - 8 * u, 3.4f * u, 16 * u}, 1.2f * u, col);
      break;
    case Icon::Right:
      p.line(P(-3, -7), P(4, 0), stroke, col);
      p.line(P(4, 0), P(-3, 7), stroke, col);
      break;
    case Icon::Download:
      p.line(P(0, -9), P(0, 3.5f), stroke, col);
      p.line(P(-5.5f, -2), P(0, 3.5f), stroke, col);
      p.line(P(0, 3.5f), P(5.5f, -2), stroke, col);
      p.line(P(-8, 9), P(8, 9), stroke, col);
      break;
    case Icon::Trash:
      p.line(P(-8.5f, -6), P(8.5f, -6), stroke, col);
      p.line(P(-3, -6), P(-2.5f, -9), stroke * 0.9f, col);
      p.line(P(-2.5f, -9), P(2.5f, -9), stroke * 0.9f, col);
      p.line(P(2.5f, -9), P(3, -6), stroke * 0.9f, col);
      p.line(P(-6, -3), P(-5, 9), stroke, col);
      p.line(P(-5, 9), P(5, 9), stroke, col);
      p.line(P(5, 9), P(6, -3), stroke, col);
      p.line(P(-1.6f, -1), P(-1.4f, 5.5f), stroke * 0.75f, col);
      p.line(P(1.6f, -1), P(1.4f, 5.5f), stroke * 0.75f, col);
      break;
    case Icon::Card:
      // A memory card: notched corner, contacts at the top.
      p.line(P(-6.5f, 10), P(-6.5f, -5), stroke, col);
      p.line(P(-6.5f, -5), P(-2, -10), stroke, col);
      p.line(P(-2, -10), P(6.5f, -10), stroke, col);
      p.line(P(6.5f, -10), P(6.5f, 10), stroke, col);
      p.line(P(6.5f, 10), P(-6.5f, 10), stroke, col);
      for (float x : {-1.5f, 1.5f, 4.f}) p.line(P(x, -6.5f), P(x, -3.5f), stroke * 0.7f, col);
      break;
    case Icon::Plane:
      // Seen from above, nose up.
      p.line(P(0, -10), P(0, 8), stroke * 1.25f, col);
      p.triangle(P(0, -3.5f), P(-10.5f, 3.5f), P(10.5f, 3.5f), col, 0.8f * u);
      p.triangle(P(0, 5), P(-4.5f, 10), P(4.5f, 10), col, 0.6f * u);
      break;
    case Icon::Warning:
      p.line(P(0, -8), P(0, 2.5f), stroke * 1.2f, col);
      p.circle(P(0, 8), 1.7f * u, col);
      break;
    case Icon::Globe:
      p.arc(c, 9 * u, stroke, 0, kPi, col);
      p.stroke({c.x - 4 * u, c.y - 9 * u, 8 * u, 18 * u}, 4 * u, stroke, col);
      p.line(P(-9, 0), P(9, 0), stroke, col);
      break;
    case Icon::Clock:
      p.arc(c, 9 * u, stroke, 0, kPi, col);
      p.line(P(0, -5.5f), P(0, 0.5f), stroke, col);
      p.line(P(0, 0.5f), P(4, 3), stroke, col);
      break;
    case Icon::Void:
      p.arc(c, 9 * u, stroke, 0, kPi, col);
      p.circle(c, 1.8f * u, col.withAlpha(col.a * 0.6f));
      break;
    case Icon::Theater:
      // A screen over two rows of seats.
      p.rect({c.x - 10 * u, c.y - 10 * u, 20 * u, 6 * u}, 1.4f * u, col);
      for (int row = 0; row < 2; ++row)
        for (int i = 0; i < 3; ++i)
          p.rect({c.x + (-9.5f + i * 7) * u, c.y + (1 + row * 5.5f) * u, 5 * u, 3.6f * u}, 1.2f * u, col);
      break;
    case Icon::Window:
      // A window onto the room: frame and panes.
      p.stroke({c.x - 10 * u, c.y - 8.5f * u, 20 * u, 17 * u}, 2 * u, stroke * 0.9f, col);
      p.line(P(0, -8.5f), P(0, 8.5f), stroke * 0.8f, col);
      p.line(P(-10, 1.5f), P(10, 1.5f), stroke * 0.8f, col);
      break;
    case Icon::Eye:
      p.arc(P(0, 10), 15 * u, stroke, kPi / 2, 0.72f, col);
      p.arc(P(0, -10), 15 * u, stroke, -kPi / 2, 0.72f, col);
      p.circle(c, 3.6f * u, col);
      break;
    case Icon::Sun:
      p.circle(c, 4.4f * u, col);
      for (int i = 0; i < 8; ++i) {
        float a = i * kPi / 4;
        p.line(P(std::cos(a) * 7.5f, std::sin(a) * 7.5f), P(std::cos(a) * 10, std::sin(a) * 10), stroke * 0.9f, col);
      }
      break;
    case Icon::Moon:
      p.arc(P(-1, 0), 7.5f * u, 4.2f * u, kPi, 1.25f, col);
      p.arc(P(-1, 0), 7.5f * u, 2 * u, kPi, 2.0f, col);
      break;
    case Icon::Adjust:
      // Arrows out to the four sides: size and distance.
      p.line(P(-10, 0), P(10, 0), stroke * 0.9f, col);
      p.line(P(0, -10), P(0, 10), stroke * 0.9f, col);
      for (int i = 0; i < 4; ++i) {
        Vec2 d{i == 0 ? 1.f : i == 1 ? -1.f : 0.f, i == 2 ? 1.f : i == 3 ? -1.f : 0.f};
        Vec2 n{-d.y, d.x};
        Vec2 tip = P(d.x * 10.5f, d.y * 10.5f);
        p.line(tip, P(d.x * 6.5f + n.x * 3.5f, d.y * 6.5f + n.y * 3.5f), stroke * 0.9f, col);
        p.line(tip, P(d.x * 6.5f - n.x * 3.5f, d.y * 6.5f - n.y * 3.5f), stroke * 0.9f, col);
      }
      break;
    case Icon::Follow:
      // A turn that comes back to the middle.
      p.arc(P(0, 2), 8.5f * u, stroke, kPi / 2 + 0.5f, 1.45f, col);
      p.triangle(P(2.5f, -10.5f), P(9.5f, -6), P(2.5f, -1.5f), col, 0.6f * u);
      p.circle(P(0, 8), 2.2f * u, col);
      break;
    case Icon::Lock:
      p.arc(P(0, -3), 5.5f * u, stroke, kPi / 2, kPi / 2, col);
      p.line(P(-5.5f, -3), P(-5.5f, 0), stroke, col);
      p.line(P(5.5f, -3), P(5.5f, 0), stroke, col);
      p.rect({c.x - 8.5f * u, c.y - 0.5f * u, 17 * u, 11 * u}, 2 * u, col);
      break;
    case Icon::Menu:
      for (float y : {-6.f, 0.f, 6.f}) p.line(P(-8, y), P(8, y), stroke, col);
      break;
    case Icon::Pin:
      // A push pin, point down: held in place.
      p.rect({c.x - 5 * u, c.y - 10.5f * u, 10 * u, 8.5f * u}, 2.2f * u, col);
      p.rect({c.x - 8.5f * u, c.y - 3.5f * u, 17 * u, 3.6f * u}, 1.8f * u, col);
      p.line(P(0, 0), P(0, 10.5f), stroke, col);
      break;
    case Icon::Gear:
      for (int i = 0; i < 8; ++i) {
        float a = i * kPi / 4 + kPi / 8;
        p.line(P(std::cos(a) * 7.5f, std::sin(a) * 7.5f), P(std::cos(a) * 9.8f, std::sin(a) * 9.8f), 3.8f * u, col);
      }
      p.arc(c, 6.6f * u, 3.4f * u, 0, kPi, col);
      break;
    case Icon::Comment:
      // A speech bubble with its tail at the lower left.
      p.stroke({c.x - 10 * u, c.y - 9 * u, 20 * u, 14.5f * u}, 4 * u, stroke * 0.9f, col);
      p.triangle(P(-6, 4.5f), P(-6, 10), P(-0.5f, 4.5f), col, 0.4f * u);
      break;
    case Icon::Heart:
      p.circle(P(-4.3f, -2.6f), 5.2f * u, col);
      p.circle(P(4.3f, -2.6f), 5.2f * u, col);
      p.triangle(P(-9.3f, -1), P(9.3f, -1), P(0, 9.5f), col, 0.6f * u);
      break;
    case Icon::Like:
      // A thumb up over its cuff.
      p.rect({c.x - 10 * u, c.y - 1 * u, 4.5f * u, 10.5f * u}, 1.2f * u, col);
      p.rect({c.x - 4 * u, c.y - 2 * u, 13 * u, 11.5f * u}, 2.5f * u, col);
      p.triangle(P(-4, -1), P(0.5f, -10), P(3.5f, -1), col, 1.2f * u);
      break;
  }
}

// ---------------------------------------------------------------- Box

void Box::drawSelf(Painter& p) {
  if (shadowBlur > 0) p.shadow(frame.offset(0, shadowBlur * 0.25f), radius, shadowBlur, theme().shadow);
  if (fill.a > 0) p.rect(frame, radius, fill);
  if (border.a > 0) p.stroke(frame, radius, 1.5f, border);
}

// ---------------------------------------------------------------- Label

void Label::setText(const std::string& t) {
  if (t == text_) return;
  bool sameLength = t.size() == text_.size();
  text_ = t;
  shaped_ = false;
  // Same-length changes (running time) keep the layout; tabular figures
  // keep the width.
  if (sameLength && maxWidth_ <= 0)
    invalidate();
  else
    invalidateLayout();
}

void Label::setWrap(float maxWidth, int maxLines) {
  if (maxWidth == maxWidth_ && maxLines == maxLines_) return;
  maxWidth_ = maxWidth;
  maxLines_ = maxLines;
  shaped_ = false;
  invalidateLayout();
}

void Label::ensureShaped(FontSystem& fonts) {
  if (shaped_) return;
  TextLayout tl = layoutText(fonts, text_, px_, weight_, maxWidth_, maxLines_);
  lines_ = std::move(tl.lines);
  textWidth_ = tl.width;
  truncated_ = tl.truncated;
  shaped_ = true;
}

Vec2 Label::measureContent(FontSystem& fonts) {
  ensureShaped(fonts);
  int n = std::max<int>(1, int(lines_.size()));
  if (text_.empty()) n = 1;
  return {std::ceil(textWidth_), std::ceil(px_ * lineSpacing * n)};
}

void Label::drawSelf(Painter& p) {
  ensureShaped(p.fonts());
  float lineH = px_ * lineSpacing;
  Rect box{frame.x + padding.l, frame.y + padding.t, frame.w - padding.l - padding.r, frame.h - padding.t - padding.b};
  for (size_t i = 0; i < lines_.size(); ++i) {
    const ShapedText& t = lines_[i];
    float x = box.x;
    if (textAlign == Align::Center) x = box.x + (box.w - t.width) * 0.5f;
    if (textAlign == Align::End) x = box.right() - t.width;
    float top = lines_.size() == 1 ? box.y + (box.h - lineH) * 0.5f : box.y + lineH * float(i);
    float baseline = top + (lineH - (t.ascender - t.descender)) * 0.5f + t.ascender;
    p.text(t, {std::round(x), std::round(baseline)}, accentColor ? theme().accent : color);
  }
}

// ---------------------------------------------------------------- Image

bool ImageSlot::set(const media::ImageRequest& r) {
  if (r.key == req.key) return false;
  req = r;
  alpha = 0;
  sawLoading = false;
  return true;
}

bool ImageSlot::step(bool& redraw) {
  TextureCache* cache = TextureCache::instance();
  if (!cache || !req.valid()) return false;
  const CachedTexture* t = cache->get(req);
  if (!t) {
    sawLoading = true;
    return false;
  }
  if (alpha >= 1) return false;
  // Already in memory when first asked for: show at once. Otherwise fade.
  float a = sawLoading ? clampf(float((cache->now() - t->readyTime) / 0.22), 0, 1) : 1.f;
  if (a != alpha) {
    alpha = a;
    redraw = true;
  }
  return alpha < 1;
}

void ImageSlot::draw(Painter& p, Rect frame, float radius, Color tint, bool contain, Vec2 focus) const {
  TextureCache* cache = TextureCache::instance();
  const CachedTexture* t = cache && req.valid() ? cache->get(req) : nullptr;
  if (!t || alpha <= 0) return;
  Rect uv{0, 0, 1, 1};
  Rect dst = frame;
  float ia = float(t->width) / float(std::max(1, t->height));
  float fa = frame.w / std::max(1.f, frame.h);
  if (contain) {
    if (ia > fa) {
      float h = frame.w / ia;
      dst = {frame.x, frame.y + (frame.h - h) * focus.y, frame.w, h};
    } else {
      float w = frame.h * ia;
      dst = {frame.x + (frame.w - w) * focus.x, frame.y, w, frame.h};
    }
  } else if (ia > fa) {
    float w = fa / ia;
    uv = {(1 - w) * focus.x, 0, w, 1};
  } else {
    float h = ia / fa;
    uv = {0, (1 - h) * focus.y, 1, h};
  }
  p.image(t->id, dst, tint.withAlpha(tint.a * alpha), contain ? 0 : radius, uv);
}

bool Image::animateSelf(float dt) {
  bool redraw = false;
  bool fading = slot_.step(redraw);
  if (redraw) invalidate();
  return fading;
}

void Image::drawSelf(Painter& p) {
  if (slot_.alpha < 1 && placeholder.a > 0 && !contain) p.rect(frame, radius, placeholder);
  slot_.draw(p, frame, radius, tint, contain, focus);
}

// ---------------------------------------------------------------- Button

Button::Button(Icon icon, std::string label, Style style)
    : icon_(icon), label_(std::move(label)), style_(style) {
  focusable = true;
}

void Button::setLabel(const std::string& l) {
  if (l == label_) return;
  label_ = l;
  shapedValid_ = false;
  invalidateLayout();
}

Vec2 Button::measureContent(FontSystem& fonts) {
  const Theme& th = theme();
  if (!shapedValid_ && !label_.empty()) {
    int px = style_ == Style::Tile ? th.textSmall : th.textBody;
    shaped_ = fonts.shape(label_, px, FontWeight::Medium);
    shapedValid_ = true;
  }
  switch (style_) {
    case Style::Round: return {th.buttonSize, th.buttonSize};
    case Style::Pill:
      return {std::ceil(th.space5 + iconSize + (label_.empty() ? 0 : th.space3 + shaped_.width) + th.space5),
              th.buttonSize};
    case Style::Tile:
      return {std::max(96.f, std::ceil(shaped_.width + th.space4 * 2)), 96};
  }
  return {th.buttonSize, th.buttonSize};
}

void Button::drawSelf(Painter& p) {
  const Theme& th = theme();
  float f = focusAnim, h = hoverAnim, pr = pressAnim;
  float scale = 1.0f + (th.focusScale - 1.0f) * f - 0.05f * pr;
  Vec2 c = frame.center();
  Rect r{c.x - frame.w * 0.5f * scale, c.y - frame.h * 0.5f * scale, frame.w * scale, frame.h * scale};
  float radius = style_ == Style::Tile ? th.radiusItem * 1.4f : r.h * 0.5f;

  // Alpha blends in linear light, where a faint white reads as a solid gray
  // disc. Cubing the fade makes it look even to the eye.
  float fa = f * f * f;
  Color bg = th.hover.withAlpha(h * (1 - f));
  if (selected_) bg = mix(bg, Color::hex(0xFFFFFF24), 1 - f);
  if (bg.a > 0) p.rect(r, radius, bg);
  if (f > 0.001f) {
    p.shadow(r.offset(0, 4), radius, 18, th.shadow.withAlpha(fa * 0.8f));
    p.rect(r, radius, th.focus.withAlpha(fa));
  }
  Color fg = mix(enabled ? th.text : th.textDim, th.textOnFocus, f);
  if (selected_ && f < 0.5f) fg = mix(th.accent, fg, f * 2);

  if (style_ == Style::Round) {
    drawIcon(p, icon_, c, iconSize * scale, fg);
  } else if (style_ == Style::Pill) {
    float x = r.x + th.space5 * scale;
    drawIcon(p, icon_, {x + iconSize * 0.5f * scale, c.y}, iconSize * scale, fg);
    if (!label_.empty()) {
      float bx = x + (iconSize + th.space3) * scale;
      float baseline = c.y + (shaped_.ascender + shaped_.descender) * 0.5f;
      p.text(shaped_, {std::round(bx), std::round(baseline)}, fg);
    }
  } else {
    drawIcon(p, icon_, {c.x, c.y - 12 * scale}, iconSize * scale, fg);
    if (!label_.empty()) {
      float baseline = c.y + 30 * scale;
      p.text(shaped_, {std::round(c.x - shaped_.width * 0.5f), std::round(baseline)},
             mix(fg, fg.withAlpha(0.75f), 1 - f));
    }
  }
}

// ---------------------------------------------------------------- ListItem

ListItem::ListItem(std::string title, std::string detail, bool sel)
    : selected(sel), title_(std::move(title)), detail_(std::move(detail)) {
  focusable = true;
}

Vec2 ListItem::measureContent(FontSystem& fonts) {
  const Theme& th = theme();
  if (!shapedValid_) {
    titleShaped_ = fonts.shape(title_, th.textBody, FontWeight::Medium);
    if (!detail_.empty()) detailShaped_ = fonts.shape(detail_, th.textSmall, FontWeight::Regular);
    shapedValid_ = true;
  }
  float w = 56 + std::max(titleShaped_.width, detail_.empty() ? 0.f : detailShaped_.width) + th.space5;
  return {std::ceil(w), detail_.empty() ? 60.f : 76.f};
}

void ListItem::drawSelf(Painter& p) {
  const Theme& th = theme();
  float f = focusAnim, h = hoverAnim;
  Rect r = frame.inset(2);
  if (h * (1 - f) > 0.001f) p.rect(r, th.radiusItem, th.hover.withAlpha(h * (1 - f)));
  if (f > 0.001f) p.rect(r, th.radiusItem, th.focus.withAlpha(f * f * f));
  Color fg = mix(th.text, th.textOnFocus, f);
  Color dim = mix(th.textDim, Color::hex(0x41464DFF), f);
  if (selected) drawIcon(p, Icon::Check, {r.x + 28, r.center().y}, 24, mix(th.accent, fg, f));
  float x = r.x + 56;
  // Too long for the row: one line ending in an ellipsis.
  float avail = r.right() - x - th.space4;
  if (titleShaped_.width > avail + 0.5f || detailShaped_.width > avail + 0.5f) {
    TextLayout t = layoutText(p.fonts(), title_, th.textBody, FontWeight::Medium, avail, 1);
    if (!t.lines.empty()) titleShaped_ = t.lines[0];
    if (!detail_.empty()) {
      TextLayout d = layoutText(p.fonts(), detail_, th.textSmall, FontWeight::Regular, avail, 1);
      if (!d.lines.empty()) detailShaped_ = d.lines[0];
    }
  }
  if (detail_.empty()) {
    float baseline = r.center().y + (titleShaped_.ascender + titleShaped_.descender) * 0.5f;
    p.text(titleShaped_, {x, std::round(baseline)}, fg);
  } else {
    p.text(titleShaped_, {x, std::round(r.y + 34)}, fg);
    p.text(detailShaped_, {x, std::round(r.y + 60)}, dim);
  }
}

// ---------------------------------------------------------------- ScrollList

Vec2 ScrollList::adjustMeasured(Vec2 size) {
  contentHeight_ = size.y;
  size.y = std::min(size.y, maxHeight);
  return size;
}

void ScrollList::afterArrange() {
  float maxScroll = this->maxScroll();
  // A finger drag may pull past the ends for a moment; the target never
  // stays there.
  float give = DragScroll::kGive;
  if (!drag_.dragging) scroll.target = clampf(scroll.target, 0, maxScroll);
  scroll.value = clampf(scroll.value, -give, maxScroll + give);
  float dy = -std::round(scroll.value);
  if (dy == 0) return;
  // Shift every descendant; frames stay absolute so hit tests work.
  std::function<void(Node&)> shift = [&](Node& n) {
    for (auto& c : n.children) {
      c->frame.y += dy;
      shift(*c);
    }
  };
  shift(*this);
}

void ScrollList::scrollTo(Node* child) {
  float top = child->frame.y + std::round(scroll.value) - frame.y;
  float bottom = top + child->frame.h;
  float t = scroll.target;
  if (anchor >= 0) {
    t = top - anchor;
  } else {
    if (top - margin < t) t = top - margin;
    if (bottom + margin > t + frame.h) t = bottom + margin - frame.h;
  }
  t = clampf(t, 0, std::max(0.f, contentHeight_ - frame.h));
  drag_.stop();
  if (t != scroll.target) {
    scroll.set(t);
    invalidateLayout();
  }
}

void ScrollList::revealChild(Node* d) {
  // Reveal the nearest marked ancestor of `d`, else the direct child that
  // holds it (a whole row, not one card).
  Node* c = d;
  Node* target = nullptr;
  while (c && c->parent != this) {
    if (c->revealTarget && !target) target = c;
    c = c->parent;
  }
  if (!target) target = c;
  if (target) scrollTo(target);
}

bool ScrollList::scrollBy(Vec2 delta) {
  float maxScroll = std::max(0.f, contentHeight_ - frame.h);
  if (maxScroll <= 0) return false;
  drag_.stop();
  scroll.set(clampf(scroll.target + delta.y, 0, maxScroll));
  invalidateLayout();
  return true;
}

void ScrollList::dragScroll(float d) {
  drag_.drag(scroll, d, maxScroll());
  invalidateLayout();
}

bool ScrollList::animateSelf(float dt) {
  bool coasting = drag_.step(scroll, dt, maxScroll());
  if (scroll.step(dt) || coasting) {
    invalidateLayout();
    return true;
  }
  return false;
}

void ScrollList::draw(Painter& p) {
  if (!visible) return;
  p.pushClip(frame);
  Node::draw(p);
  p.popClip();
}

// ---------------------------------------------------------------- ScrubBar

ScrubBar::ScrubBar() { focusable = true; }

void ScrubBar::setTimes(double position, double duration, double cached) {
  if (position == position_ && duration == duration_ && cached == cached_) return;
  // Redraw only when the fill moves by at least a pixel-ish.
  double frac = duration > 0 ? std::fabs(position - position_) / duration : 1;
  position_ = position;
  duration_ = duration;
  cached_ = cached;
  if (frac * frame.w > 0.5 || dragging_) invalidate();
}

void ScrubBar::setChapters(std::vector<double> chapters) {
  chapters_ = std::move(chapters);
  invalidate();
}

Rect ScrubBar::trackRect() const {
  return {frame.x + 8, frame.bottom() - 22, frame.w - 16, 6};
}

double ScrubBar::timeAt(float x) const {
  Rect t = trackRect();
  return clampf((x - t.x) / t.w, 0, 1) * duration_;
}

bool ScrubBar::onNav(Dir d) {
  if (d != Dir::Left && d != Dir::Right) return false;
  if (duration_ <= 0) return true;
  double base = dragging_ ? dragTime_ : position_;
  double t = std::clamp(base + (d == Dir::Right ? stepSeconds : -stepSeconds), 0.0, duration_);
  position_ = t;
  navHold_ = 1.4f;
  if (onSeek) onSeek(t, true);
  invalidate();
  return true;
}

void ScrubBar::onPointer(const PointerEvent& e) {
  hoverX_ = e.pos.x;
  switch (e.type) {
    case PointerEvent::Down:
      dragging_ = true;
      dragTime_ = timeAt(e.pos.x);
      if (onSeek) onSeek(dragTime_, false);
      break;
    case PointerEvent::Move:
      if (dragging_) {
        dragTime_ = timeAt(e.pos.x);
        if (onSeek) onSeek(dragTime_, false);
      }
      break;
    case PointerEvent::Up:
      if (dragging_) {
        dragTime_ = timeAt(e.pos.x);
        position_ = dragTime_;
        if (onSeek) onSeek(dragTime_, true);
      }
      dragging_ = false;
      break;
    case PointerEvent::Cancel:
      dragging_ = false;
      hoverX_ = -1;
      break;
  }
  invalidate();
}

bool ScrubBar::animateSelf(float dt) {
  if (navHold_ > 0) navHold_ = focused ? std::max(0.f, navHold_ - dt) : 0.f;
  bool showing = hovered || dragging_ || navHold_ > 0;
  hoverAlpha_.set(showing ? 1.f : 0.f);
  if (!showing && hoverAlpha_.value == 0) hoverX_ = -1;
  // While the bubble shows, previews may still be arriving.
  return hoverAlpha_.step(dt) || (showing && previewProvider);
}

void ScrubBar::drawSelf(Painter& p) {
  const Theme& th = theme();
  float active = std::max<float>(focusAnim, std::max<float>(hoverAnim, dragging_ ? 1.f : 0.f));
  Rect t = trackRect();
  float grow = 4 * active;
  Rect tr{t.x, t.y - grow * 0.5f, t.w, t.h + grow};
  float rad = tr.h * 0.5f;
  double shown = displayPosition();
  float frac = duration_ > 0 ? float(shown / duration_) : 0;
  float cfrac = duration_ > 0 ? float(std::min(cached_, duration_) / duration_) : 0;

  p.rect(tr, rad, th.track);
  if (cfrac > frac) p.rect({tr.x, tr.y, tr.w * cfrac, tr.h}, rad, th.trackBuffered.withAlpha(0.35f));
  if (frac > 0) p.rect({tr.x, tr.y, std::max(tr.h, tr.w * frac), tr.h}, rad, th.trackFill);
  // Chapter marks: thin gaps cut into the track.
  for (double ch : chapters_) {
    if (duration_ <= 0 || ch <= 0.5 || ch >= duration_ - 0.5) continue;
    float x = tr.x + tr.w * float(ch / duration_);
    p.rect({x - 1.5f, tr.y - 1, 3, tr.h + 2}, 0, Color::hex(0x15171BFF));
  }
  // Thumb.
  float thumbR = 7 + 4 * active;
  Vec2 tc{tr.x + tr.w * frac, tr.center().y};
  if (focusAnim > 0.01f) p.circle(tc, thumbR + 6, th.focus.withAlpha(0.25f * focusAnim));
  p.circle(tc, thumbR * (0.6f + 0.4f * active), th.trackFill.withAlpha(0.6f + 0.4f * active));

  // Hover or drag time bubble.
  float ha = hoverAlpha_;
  bool byNav = navHold_ > 0 && !dragging_ && !hovered;
  if (ha > 0.01f && (hoverX_ >= 0 || byNav) && duration_ > 0) {
    float x = dragging_ || byNav ? tc.x : clampf(hoverX_, tr.x, tr.right());
    double tt = dragging_ ? dragTime_ : byNav ? position_ : timeAt(x);
    ShapedText s = p.fonts().shape(formatTime(tt), th.textSmall, FontWeight::Medium);
    float bw = s.width + 24, bh = 34;
    float bx = clampf(x - bw * 0.5f, frame.x, frame.right() - bw);
    Rect bubble{bx, tr.y - bh - 12, bw, bh};
    p.pushOpacity(ha);
    // Preview thumbnail above the time, when a provider is set. The panel
    // needs headroom above the bar for it.
    Preview pv;
    if (previewProvider && previewProvider(tt, pv) && pv.texture && pv.width > 0 && pv.height > 0) {
      float w = 256, h = w * float(pv.height) / float(pv.width);
      float px = clampf(x - w * 0.5f, frame.x, frame.right() - w);
      Rect img{px, bubble.y - h - 10, w, h};
      p.shadow(img, 10, 14, th.shadow);
      p.rect(img.inset(-3), 12, th.focus);
      p.image(pv.texture, img, Color{1, 1, 1, 1}, 10, pv.uv);
    }
    p.rect(bubble, 10, th.focus);
    p.text(s, {std::round(bx + 12), std::round(bubble.y + 24)}, th.textOnFocus);
    p.popOpacity();
  }
}

}  // namespace mt::ui
