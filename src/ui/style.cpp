#include "ui/style.h"

#include <algorithm>
#include <cmath>

#include "ui/theme.h"
#include "ui/widgets.h"

namespace mt::ui {

namespace {

Backdrop gBackdrop;

Color hex(uint32_t v) { return Color::hex(v); }
Color white(float a) { return {1, 1, 1, a}; }
Color black(float a) { return {0, 0, 0, a}; }

// Deep sea water in the glass, so it reads cool and dark rather than
// milky over a bright sky.
const Color kWater = Color::hex(0x0A3352FF);
constexpr float kWaterPage = 0.6f;
constexpr float kWaterPanel = 0.58f;
// How much the frosted world behind is darkened before the water goes in.
constexpr float kShade = 0.42f;
constexpr float kGrain = 0.014f;
constexpr float kPageRadius = 44;
// Light from the surface, faint at the top of the glass.
const Color kLight = Color::hex(0x7FD4E6FF);
// Under text on artwork: near black with a little blue.
const Color kScrim = Color::hex(0x01070DFF);
// Small capitals over groups and the view menu's rows.
const Color kCapitals = Color::hex(0x9CC9D4FF);

// Light outside a shape only, fading over `spread` pixels: glass is clear,
// so a shadow under it would tint it from inside.
void halo(Painter& p, const Rect& r, float radius, float spread, Color c) {
  if (c.a < 0.003f) return;
  constexpr int kSteps = 8;
  float step = spread / kSteps;
  for (int i = 0; i < kSteps; ++i) {
    float d = step * (i + 0.5f), t = (i + 0.5f) / kSteps;
    p.stroke(r.inset(-d), radius + d, step + 0.5f, c.withAlpha(c.a * (1 - t) * (1 - t)));
  }
}


// The backdrop's texture coordinates for `r` on the panel being drawn.
bool backdropUv(const Painter& p, const Rect& r, Rect& uv) {
  const Backdrop& b = gBackdrop;
  if (!b.texture || b.size.x <= 0 || b.size.y <= 0) return false;
  Vec2 o = p.offset();
  uv = {(r.x + o.x) / b.size.x, (r.y + o.y) / b.size.y, r.w / b.size.x, r.h / b.size.y};
  return true;
}

}  // namespace

void setBackdrop(const Backdrop& b) { gBackdrop = b; }
const Backdrop& backdrop() { return gBackdrop; }

// ---------------------------------------------------------------- type

TypeLook typeFor(TextRole role, int px, FontWeight weight, Color color) {
  TypeLook t{px, weight, false, 0, color};
  if (role == TextRole::Hero) t.px = 68;
  if (role == TextRole::Title) t.px = 56;
  if (role == TextRole::GroupHeading || role == TextRole::Caption) {
    t.upper = true;
    t.px = role == TextRole::Caption ? type::kCaption : type::kPageSmall;
    t.weight = FontWeight::SemiBold;
    t.tracking = 2;
    t.color = kCapitals;
  }
  return t;
}

std::string upperAscii(const std::string& s) {
  std::string u = s;
  for (char& c : u)
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
  return u;
}

void applyTracking(ShapedText& t, float tracking) {
  if (tracking == 0 || t.glyphs.empty()) return;
  // Glyphs of one character share a cluster; spread between characters.
  int n = 0;
  uint32_t last = t.glyphs.front().cluster;
  for (auto& g : t.glyphs) {
    if (g.cluster != last) {
      ++n;
      last = g.cluster;
    }
    g.x += float(n) * tracking;
  }
  t.width += float(n) * tracking;
}

// ---------------------------------------------------------------- surfaces

void drawGlass(Painter& p, const Rect& r, float radius, float strength, Color tint) {
  if (strength < 0.003f) return;
  Rect uv;
  if (backdropUv(p, r, uv)) {
    Color c = white(strength);
    Color cs[4] = {c, c, c, c};
    p.image(gBackdrop.texture, r, cs, radius, uv, kGrain);
  } else {
    p.rect(r, radius, hex(0x15171CFF).withAlpha(strength));
  }
  // Darker first, so the water reads deep over a bright sky.
  p.rect(r, radius, black(kShade * strength));
  if (tint.a > 0.002f) p.rect(r, radius, tint.withAlpha(tint.a * strength));
  // Light from above in the water instead of a milky layer.
  p.rect(r, radius, kLight.withAlpha(0.045f * strength), kLight.withAlpha(0));
}

void drawRim(Painter& p, const Rect& r, float radius, float strength) {
  if (strength < 0.003f) return;
  p.stroke(r, radius, 1.5f, white(0.50f * strength), white(0.07f * strength));
}

void drawPlatter(Painter& p, const Rect& r, float radius, float fill, float rim) {
  if (fill > 0.002f) p.rect(r, radius, white(fill * 1.25f), white(fill * 0.8f));
  drawRim(p, r, radius, rim);
}

void drawWell(Painter& p, const Rect& r, float radius, float rim) {
  p.rect(r, radius, kScrim.withAlpha(0.62f), kScrim.withAlpha(0.5f));
  // Lit from above: the rim is brighter along the bottom edge of a well.
  if (rim > 0.003f) p.stroke(r, radius, 1.5f, white(0.06f * rim / 0.35f), white(0.22f * rim / 0.35f));
}

void drawGlow(Painter& p, const Rect& r, float radius, float k) {
  if (k < 0.003f) return;
  // A pale glow outside it, no brighter fill.
  halo(p, r, radius, 22, theme().glow.withAlpha(0.22f * k));
}

void drawPanel(Painter& p, const Rect& r, float radius, float shadowBlur, bool popup) {
  if (shadowBlur > 0) p.shadow(r.offset(0, shadowBlur * 0.45f), radius, shadowBlur * 1.5f, black(0.45f));
  drawGlass(p, r, radius, 1, kWater.withAlpha(popup ? kWaterPanel - 0.06f : kWaterPanel));
  drawRim(p, r, radius, 1);
}

void drawPage(Painter& p, const Rect& page) {
  drawGlass(p, page, kPageRadius, 1, kWater.withAlpha(kWaterPage));
  // Light from the surface far above, under everything on the page.
  p.shadow({page.x + page.w * 0.3f, page.y - 460, page.w * 0.6f, 560}, 280, 460, kLight.withAlpha(0.035f));
}

void drawPageOver(Painter& p, const Rect& page) {
  drawRim(p, page, kPageRadius, 1);
  p.keepInside(page, kPageRadius);
}

void drawPageVeil(Painter& p, const Rect& r, float a0, float a1, bool vertical) {
  // Dark water first, the page's glass only as it nears solid: what fades
  // under it darkens rather than turning milky.
  auto corners = [&](float k0, float k1, Color c, Color* out) {
    out[0] = c.withAlpha(k0);
    out[1] = c.withAlpha(vertical ? k0 : k1);
    out[2] = c.withAlpha(k1);
    out[3] = c.withAlpha(vertical ? k1 : k0);
  };
  Color sc[4];
  corners(a0, a1, kScrim, sc);
  p.gradient(r, sc);
  float g0 = std::pow(a0, 2.5f), g1 = std::pow(a1, 2.5f);
  if (g0 + g1 < 0.004f) return;
  Color cs[4];
  corners(g0, g1, white(1), cs);
  Rect uv;
  if (backdropUv(p, r, uv)) {
    p.image(gBackdrop.texture, r, cs, 0, uv, kGrain);
  } else {
    Color bs[4];
    corners(g0, g1, hex(0x15171CFF), bs);
    p.gradient(r, bs);
  }
  Color tc[4];
  corners(g0 * kShade, g1 * kShade, black(1), tc);
  p.gradient(r, tc);
  corners(g0 * kWaterPage, g1 * kWaterPage, kWater, tc);
  p.gradient(r, tc);
}

Color scrimColor() { return kScrim; }

// ---------------------------------------------------------------- states

void drawElevation(Painter& p, const Rect& r, float radius, float lift, bool rest) {
  const Theme& th = theme();
  float a = rest ? lerpf(th.restShadow.alpha, th.liftShadow.alpha, lift) : th.liftShadow.alpha * lift;
  float blur = rest ? lerpf(th.restShadow.blur, th.liftShadow.blur, lift) : th.liftShadow.blur;
  float dy = rest ? lerpf(th.restShadow.offsetY, th.liftShadow.offsetY, lift) : th.liftShadow.offsetY * lift;
  drawGlow(p, r, radius, lift);
  if (a < 0.003f) return;
  p.shadow(r.offset(0, dy), radius, blur, Color{0, 0, 0, a});
}

void drawSheen(Painter& p, const Rect& r, float radius, float k) {
  if (k < 0.003f) return;
  Color top = theme().sheen.withAlpha(theme().sheen.a * k);
  p.rect(r, radius, top, top.withAlpha(0));
}

void drawFlash(Painter& p, const Rect& r, float radius, float press) {
  if (press < 0.003f) return;
  p.rect(r, radius, theme().flash.withAlpha(theme().flash.a * press));
}

void drawFocusRing(Painter& p, const Rect& r, float radius, float k) {
  if (k < 0.003f) return;
  const Theme& th = theme();
  float g = th.focusRingGap + th.focusRingWidth * 0.5f;
  Rect ring = r.inset(-g);
  // A white ring in a glow of the accent.
  halo(p, ring, radius + g, 16, th.accent.withAlpha(0.45f * k * k));
  p.stroke(ring, radius + g, th.focusRingWidth, th.focus.withAlpha(th.focus.a * k * k));
}

void drawSurface(Painter& p, const Rect& r, float radius, float shadowBlur, bool popup) {
  drawPanel(p, r, radius, shadowBlur, popup);
}

// ---------------------------------------------------------------- controls

Color drawControl(Painter& p, const Rect& r, float radius, const Look& k, ControlKind kind, bool selected,
                  bool enabled) {
  const Theme& th = theme();
  Color fg = enabled ? th.text : th.textFaint;
  float lift = k.lift;
  // Neutral glass, Play included; hover and focus glow round it.
  if (kind != ControlKind::Tab) drawGlow(p, r, radius, lift);
  if (kind == ControlKind::Primary || kind == ControlKind::Secondary || kind == ControlKind::Chosen ||
      kind == ControlKind::Danger)
    p.shadow(r.offset(0, 5 + 4 * lift), radius, 16 + 8 * lift, black(0.24f + 0.08f * lift));
  switch (kind) {
    case ControlKind::Primary:
      drawPlatter(p, r, radius, 0.19f + 0.04f * lift, 1.1f + 0.3f * lift);
      break;
    case ControlKind::Chosen:
      drawPlatter(p, r, radius, 0.22f + 0.04f * lift, 1.f);
      break;
    case ControlKind::Tab: {
      fg = mix(selected ? th.text : th.textDim, th.text, lift);
      Rect u{r.x + 18, r.bottom() - 6, r.w - 36, 3};
      if (selected) {
        p.shadow(u, 1.5f, 12, th.accent.withAlpha(0.6f));
        p.rect(u, 1.5f, th.accent);
      } else if (lift > 0.003f) {
        p.rect(u, 1.5f, white(0.45f * lift));
      }
      break;
    }
    case ControlKind::Quiet:
      drawPlatter(p, r, radius, 0.08f * lift, 0.9f * lift);
      break;
    case ControlKind::Secondary:
      drawPlatter(p, r, radius, 0.08f + 0.03f * lift, 0.55f + 0.5f * lift);
      break;
    case ControlKind::Danger:
      p.rect(r, radius, mix(th.dangerFill, th.dangerFillHover, lift));
      drawRim(p, r, radius, 0.6f + 0.4f * lift);
      fg = th.text;
      break;
  }
  drawFlash(p, r, radius, k.press);
  drawFocusRing(p, r, radius, k.focus);
  return fg;
}

void drawTileBack(Painter& p, const Rect& r, float radius, const Look& k) {
  drawGlow(p, r, radius, k.lift);
  drawPlatter(p, r, radius, 0.06f + 0.03f * k.lift, 0.45f + 0.5f * k.lift);
  drawFlash(p, r, radius, k.press);
  drawFocusRing(p, r, radius, k.focus);
}

Color wellColor(bool on, float lift) {
  const Theme& th = theme();
  return on ? th.accent : mix(th.well, th.wellHover, lift);
}

void drawRowHighlight(Painter& p, const Rect& r, float radius, const Look& k) {
  if (k.lift > 0.002f) {
    drawGlow(p, r, radius, k.lift * 0.7f);
    drawPlatter(p, r, radius, 0.07f * k.lift, 0.8f * k.lift);
  }
  drawFlash(p, r, radius, k.press);
  drawFocusRing(p, r, radius, k.focus);
}

void drawGroupBack(Painter& p, const Rect& r, float radius) {
  // Cool, not white: a grey group would turn the water milky.
  p.rect(r, radius, kLight.withAlpha(0.05f), kLight.withAlpha(0.025f));
  drawRim(p, r, radius, 0.4f);
}

float drawSwitch(Painter& p, Vec2 rc, bool on, float lift) {
  const Theme& th = theme();
  float w = 64, h = 38;
  Rect t{rc.x - w, rc.y - h * 0.5f, w, h};
  p.rect(t, h * 0.5f, on ? th.accent : white(0.16f + 0.06f * lift));
  drawRim(p, t, h * 0.5f, 0.7f);
  Vec2 c{on ? t.right() - h * 0.5f : t.x + h * 0.5f, rc.y};
  p.shadow({c.x - 14, c.y - 12, 28, 28}, 14, 8, black(0.3f));
  p.circle(c, 15, white(1));
  return w;
}

// ---------------------------------------------------------------- cards

void drawCardUnder(Painter& p, const Rect& r, float radius, const Look& k) {
  drawElevation(p, r, radius, k.lift, true);
}

void drawCardOver(Painter& p, const Rect& r, float radius, const Look& k) {
  // No sheen: artwork stays as it is. A thin lit edge, brighter lifted.
  p.stroke(r, radius, 1.5f, white(0.16f + 0.45f * k.lift), white(0.03f + 0.12f * k.lift));
  drawFlash(p, r, radius, k.press);
}

}  // namespace mt::ui
