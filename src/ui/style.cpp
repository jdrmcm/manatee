#include "ui/style.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "ui/theme.h"
#include "ui/widgets.h"

namespace mt::ui {

namespace {

StyleId gStyle = StyleId::Current;
Backdrop gBackdrop;

Color hex(uint32_t v) { return Color::hex(v); }
Color white(float a) { return {1, 1, 1, a}; }
Color black(float a) { return {0, 0, 0, a}; }

// Ocean: the page runs from deep teal at the top through navy to near
// black, as water darkens with depth.
const Color kOceanTop = Color::hex(0x0E3550FF);
const Color kOceanMid = Color::hex(0x081C2FFF);
const Color kOceanBottom = Color::hex(0x02080FFF);
constexpr float kOceanMidY = 480;
Color oceanAt(float y) {
  if (y <= kOceanMidY) return mix(kOceanTop, kOceanMid, clampf(y / kOceanMidY, 0, 1));
  return mix(kOceanMid, kOceanBottom, clampf((y - kOceanMidY) / (1080 - kOceanMidY), 0, 1));
}

// Soft patches of light near the top of the Ocean page, as sun through
// water: x, y, width, height (page pixels) and alpha.
const float kCaustics[][5] = {
    {980, 40, 420, 150, 0.060f},  {1420, 120, 360, 130, 0.050f}, {1240, 260, 300, 110, 0.040f},
    {620, 90, 340, 120, 0.035f},  {1650, 300, 260, 100, 0.035f}, {300, 200, 280, 100, 0.025f},
    {1080, 380, 240, 90, 0.025f},
};

// Glass: how much the frosted world behind is darkened, so white text
// holds its contrast over a bright sky.
constexpr float kGlassShadePage = 0.16f;
constexpr float kGlassShadePanel = 0.12f;
constexpr float kGrain = 0.014f;
constexpr float kPageRadius = 44;

// Tide: Glass with deep sea water in it, so it reads cool and dark
// rather than milky, and Ocean's glows for hover and focus.
const Color kTideWater = Color::hex(0x0A3352FF);
constexpr float kTideWaterPage = 0.6f;
constexpr float kTideWaterPanel = 0.58f;
constexpr float kTideShade = 0.35f;
// Light from the surface, faint at the top of the glass.
const Color kTideLight = Color::hex(0x7FD4E6FF);
// Under text on artwork: near black with a little blue.
const Color kTideScrim = Color::hex(0x01070DFF);

void glassTheme(Theme& t) {
  t.page = hex(0x101216FF);
  t.panel = hex(0x1A1C22FF);
  t.panelTop = hex(0x22252CFF);
  t.panelBorder = white(0.18f);
  t.popup = hex(0x1D2026FF);
  t.popupTop = hex(0x262930FF);
  t.shadow = black(0.5f);
  t.group = white(0.06f);
  t.separator = white(0.10f);
  t.placeholder = white(0.08f);
  t.text = hex(0xFFFFFFFF);
  t.textDim = hex(0xC2C7CFFF);
  t.textFaint = hex(0x8F959FFF);
  t.textOnPrimary = hex(0xFFFFFFFF);
  t.control = white(0.10f);
  t.controlHover = white(0.22f);
  t.tile = white(0.07f);
  t.rowHover = white(0.12f);
  t.well = white(0.14f);
  t.wellHover = white(0.24f);
  t.chip = white(0.16f);
  t.chipBorder = white(0.55f);
  t.textMeta = hex(0xE4E7ECFF);
  t.textCard = hex(0xE8EBEFFF);
  t.focus = white(0.95f);
  t.sheen = white(0.20f);
  t.flash = white(0.22f);
  t.track = white(0.24f);
  t.trackBuffered = white(0.40f);
  t.chapterMark = black(0.55f);
  t.radiusPanel = 40;
  t.radiusCard = 22;
  t.radiusItem = 18;
  t.liftCard = 1.05f;
  t.liftButton = 1.04f;
  t.restShadow = {18, 6, 0.40f};
  t.liftShadow = {40, 16, 0.55f};
}

void oceanTheme(Theme& t) {
  t.page = hex(0x061423FF);
  t.panel = hex(0x0A1C2DFF);
  t.panelTop = hex(0x0F2840FF);
  t.panelBorder = hex(0x5CE1E633);
  t.popup = hex(0x0C2134FF);
  t.popupTop = hex(0x123049FF);
  t.shadow = hex(0x00050ACCU);
  t.group = hex(0x0B2134FF);
  t.separator = hex(0x5CE1E61C);
  t.placeholder = hex(0x0F2A3FFF);
  t.text = hex(0xE8F4F7FF);
  t.textDim = hex(0x8EADBDFF);
  t.textFaint = hex(0x62818FFF);
  t.textOnPrimary = hex(0x03202BFF);
  t.textOnFocus = hex(0x03202BFF);
  t.control = hex(0x15354FFF);
  t.controlHover = hex(0x1B4462FF);
  t.tile = hex(0x102A40FF);
  t.primary = hex(0x3ED3DCFF);
  t.primaryHover = hex(0x6BE6ECFF);
  t.rowHover = hex(0x12304AFF);
  t.well = hex(0x163A55FF);
  t.wellHover = hex(0x1E4B6CFF);
  t.chip = hex(0x5CE1E624);
  t.chipBorder = hex(0x8FE6EC99);
  t.textMeta = hex(0xCFE3EAFF);
  t.textCard = hex(0xCFE3EAFF);
  t.glow = hex(0x48D6E0FF);
  t.focus = hex(0x8CEFF3FF);
  t.sheen = hex(0x5CE1E61A);
  t.flash = hex(0x5CE1E633);
  t.track = hex(0xFFFFFF26);
  t.trackFill = hex(0x5CE1E6FF);
  t.trackBuffered = hex(0x5CE1E655);
  t.chapterMark = hex(0x0A1C2DFF);
  t.radiusPanel = 28;
  t.radiusCard = 16;
  t.radiusItem = 12;
  t.liftCard = 1.04f;
  t.liftButton = 1.03f;
  t.liftRow = 1.0f;
}

void tideTheme(Theme& t) {
  glassTheme(t);
  t.page = hex(0x07131DFF);
  t.panel = hex(0x0B1A27FF);
  t.panelTop = hex(0x102334FF);
  t.panelBorder = white(0.16f);
  t.popup = hex(0x0E1F2EFF);
  t.popupTop = hex(0x14293BFF);
  t.shadow = hex(0x00050ACCU);
  t.group = white(0.05f);
  t.separator = hex(0xBFE6F01AU);
  t.placeholder = hex(0x9FD8E614U);
  t.textDim = hex(0xBAC8D2FF);
  t.textFaint = hex(0x8697A5FF);
  t.control = white(0.08f);
  t.controlHover = white(0.14f);
  t.rowHover = white(0.08f);
  t.chip = white(0.14f);
  t.textMeta = hex(0xE3EAEFFF);
  t.textCard = hex(0xE6EDF1FF);
  t.glow = hex(0xA6E8F2FF);
  t.sheen = white(0.10f);
  t.track = white(0.22f);
}

void floatingTheme(Theme& t) {
  t.page = hex(0x000000FF);
  t.panel = hex(0x15171BFF);
  t.panelTop = hex(0x1D2025FF);
  t.shadow = black(0.55f);
  t.group = white(0);
  t.separator = white(0.14f);
  t.placeholder = white(0.08f);
  t.text = hex(0xFFFFFFFF);
  t.textDim = hex(0xD0D4DAFF);
  t.textFaint = hex(0xA3A8B0FF);
  t.control = white(0);
  t.controlHover = white(0.14f);
  t.tile = white(0);
  t.rowHover = white(0.12f);
  t.well = white(0.12f);
  t.wellHover = white(0.22f);
  t.chip = white(0.18f);
  t.chipBorder = white(0.7f);
  t.textMeta = hex(0xEEF0F3FF);
  t.textCard = hex(0xEEF0F3FF);
  t.track = white(0.30f);
  t.chapterMark = black(0.6f);
  t.radiusPanel = 32;
  t.radiusCard = 14;
  t.radiusItem = 16;
  t.liftCard = 1.08f;
  t.liftButton = 1.04f;
  t.restShadow = {30, 12, 0.55f};
  t.liftShadow = {48, 22, 0.7f};
}

// A light glass platter on top of glass: a pale fill and a lit rim.
void glassPlatter(Painter& p, const Rect& r, float radius, float fill, float rim) {
  if (fill > 0.002f) p.rect(r, radius, white(fill * 1.25f), white(fill * 0.8f));
  drawRim(p, r, radius, rim);
}

// Ocean's light round a lifted thing: a soft glow outside it and a lit
// edge. Draw before the fill.
void oceanGlow(Painter& p, const Rect& r, float radius, float k) {
  if (k < 0.003f) return;
  const Theme& th = theme();
  p.shadow(r, radius, 30, th.glow.withAlpha(0.42f * k));
}
void oceanEdge(Painter& p, const Rect& r, float radius, float k, float rest = 0) {
  float a = rest + (0.95f - rest) * k;
  if (a < 0.003f) return;
  Color g = theme().glow;
  p.stroke(r, radius, 1.5f, g.withAlpha(a), g.withAlpha(a * 0.55f));
}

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

// Tide's light round a lifted thing: a pale glow outside it, no brighter
// fill.
void tideGlow(Painter& p, const Rect& r, float radius, float k) {
  if (k < 0.003f) return;
  halo(p, r, radius, 22, theme().glow.withAlpha(0.22f * k));
}

// Floating: the glass that fades in under the ray.
void floatingBacking(Painter& p, const Rect& r, float radius, float k) {
  if (k < 0.003f) return;
  p.shadow(r.offset(0, 10 * k), radius, 28, black(0.35f * k));
  drawGlass(p, r, radius, k, black(0.12f));
  drawRim(p, r, radius, 0.9f * k);
}

}  // namespace

StyleId style() { return gStyle; }

const char* styleName(StyleId s) {
  switch (s) {
    case StyleId::Current: return "current";
    case StyleId::Glass: return "glass";
    case StyleId::Ocean: return "ocean";
    case StyleId::Floating: return "floating";
    case StyleId::Tide: return "tide";
  }
  return "current";
}

bool parseStyle(const std::string& name, StyleId& out) {
  for (StyleId s : {StyleId::Current, StyleId::Glass, StyleId::Ocean, StyleId::Floating, StyleId::Tide})
    if (name == styleName(s)) {
      out = s;
      return true;
    }
  return false;
}

void setStyle(StyleId s) {
  gStyle = s;
  Theme& t = editableTheme();
  Color accent = t.accent;
  t = Theme{};
  switch (s) {
    case StyleId::Current: break;
    case StyleId::Glass: glassTheme(t); break;
    case StyleId::Ocean: oceanTheme(t); break;
    case StyleId::Floating: floatingTheme(t); break;
    case StyleId::Tide: tideTheme(t); break;
  }
  deriveAccent(t, accent);
}

const char* defaultAccentFor(StyleId s) {
  switch (s) {
    case StyleId::Current: return "iris";
    case StyleId::Glass: return "glacier";
    case StyleId::Ocean: return "lagoon";
    case StyleId::Floating: return "silver";
    case StyleId::Tide: return "lagoon";
  }
  return "iris";
}

bool pageSeeThrough() { return gStyle != StyleId::Current; }
bool usesBackdrop() { return gStyle == StyleId::Glass || gStyle == StyleId::Floating || gStyle == StyleId::Tide; }

void setBackdrop(const Backdrop& b) { gBackdrop = b; }
const Backdrop& backdrop() { return gBackdrop; }

// ---------------------------------------------------------------- type

TypeLook typeFor(TextRole role, int px, FontWeight weight, Color color) {
  TypeLook t{px, weight, false, 0, color};
  const Theme& th = theme();
  switch (gStyle) {
    case StyleId::Current: break;
    case StyleId::Glass:
      if (role == TextRole::Hero) t.px = 68;
      if (role == TextRole::Title) t.px = 56;
      if (role == TextRole::GroupHeading) t.px = type::kPageMeta;
      break;
    case StyleId::Ocean:
      if (role == TextRole::Hero || role == TextRole::Title) t.weight = FontWeight::Medium;
      if (role == TextRole::Section) {
        t.px = 28;
        t.weight = FontWeight::Medium;
        t.tracking = 0.4f;
        t.color = hex(0xA9E4EAFF);
      }
      if (role == TextRole::GroupHeading || role == TextRole::Caption) {
        t.upper = true;
        t.px = role == TextRole::Caption ? type::kCaption : type::kPageSmall;
        t.weight = FontWeight::SemiBold;
        t.tracking = 2;
        t.color = hex(0x6FC9D1FF);
      }
      break;
    case StyleId::Floating:
      if (role == TextRole::Hero) t.px = 72;
      if (role == TextRole::Title) {
        t.px = 60;
        t.weight = FontWeight::Regular;
      }
      if (role == TextRole::Section || role == TextRole::GroupHeading || role == TextRole::Caption) {
        t.upper = true;
        t.px = role == TextRole::Section ? 22 : role == TextRole::Caption ? type::kCaption : type::kPageSmall;
        t.weight = FontWeight::SemiBold;
        t.tracking = role == TextRole::Section ? 3 : 2.5f;
        t.color = th.textDim;
      }
      break;
    case StyleId::Tide:
      if (role == TextRole::Hero) t.px = 68;
      if (role == TextRole::Title) t.px = 56;
      if (role == TextRole::GroupHeading || role == TextRole::Caption) {
        t.upper = true;
        t.px = role == TextRole::Caption ? type::kCaption : type::kPageSmall;
        t.weight = FontWeight::SemiBold;
        t.tracking = 2;
        t.color = hex(0x9CC9D4FF);
      }
      break;
  }
  return t;
}

Color textShadow() { return gStyle == StyleId::Floating ? black(0.9f) : black(0); }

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
  const Backdrop& b = gBackdrop;
  if (b.texture && b.size.x > 0 && b.size.y > 0) {
    Vec2 o = p.offset();
    Rect uv{(r.x + o.x) / b.size.x, (r.y + o.y) / b.size.y, r.w / b.size.x, r.h / b.size.y};
    Color c = white(strength);
    Color cs[4] = {c, c, c, c};
    p.image(b.texture, r, cs, radius, uv, kGrain);
  } else {
    p.rect(r, radius, hex(0x15171CFF).withAlpha(strength));
  }
  // Tide: darker first, so the water reads deep over a bright sky.
  if (gStyle == StyleId::Tide) p.rect(r, radius, black(kTideShade * strength));
  if (tint.a > 0.002f) p.rect(r, radius, tint.withAlpha(tint.a * strength));
  if (gStyle == StyleId::Tide) {
    // Light from above in the water instead of a milky layer.
    p.rect(r, radius, kTideLight.withAlpha(0.045f * strength), kTideLight.withAlpha(0));
    return;
  }
  // Glass over black still reads as glass: a faint milky layer.
  p.rect(r, radius, white(0.035f * strength), white(0.015f * strength));
}

void drawRim(Painter& p, const Rect& r, float radius, float strength) {
  if (strength < 0.003f) return;
  p.stroke(r, radius, 1.5f, white(0.50f * strength), white(0.07f * strength));
}

void drawPanel(Painter& p, const Rect& r, float radius, float shadowBlur, bool popup) {
  const Theme& th = theme();
  switch (gStyle) {
    case StyleId::Current:
      if (shadowBlur > 0) p.shadow(r.offset(0, shadowBlur * 0.3f), radius, shadowBlur, th.shadow);
      p.rect(r, radius, popup ? th.popupTop : th.panelTop, popup ? th.popup : th.panel);
      p.stroke(r, radius, 1.5f, th.panelBorder);
      return;
    case StyleId::Glass:
      if (shadowBlur > 0) p.shadow(r.offset(0, shadowBlur * 0.45f), radius, shadowBlur * 1.5f, black(0.42f));
      drawGlass(p, r, radius, 1, black(popup ? kGlassShadePanel - 0.08f : kGlassShadePanel));
      drawRim(p, r, radius, 1);
      return;
    case StyleId::Tide:
      if (shadowBlur > 0) p.shadow(r.offset(0, shadowBlur * 0.45f), radius, shadowBlur * 1.5f, black(0.45f));
      drawGlass(p, r, radius, 1, kTideWater.withAlpha(popup ? kTideWaterPanel - 0.06f : kTideWaterPanel));
      drawRim(p, r, radius, 1);
      return;
    case StyleId::Ocean:
      if (shadowBlur > 0) p.shadow(r.offset(0, shadowBlur * 0.35f), radius, shadowBlur * 1.3f, th.shadow);
      p.rect(r, radius, popup ? th.popupTop : th.panelTop, popup ? th.popup : th.panel);
      p.rect({r.x, r.y, r.w, std::min(r.h, 110.f)}, radius, th.glow.withAlpha(0.07f), th.glow.withAlpha(0));
      p.stroke(r, radius, 1.5f, th.glow.withAlpha(0.32f), th.glow.withAlpha(0.08f));
      return;
    case StyleId::Floating:
      if (popup) {
        // A list needs something to sit on: glass, as under the ray.
        if (shadowBlur > 0) p.shadow(r.offset(0, shadowBlur * 0.45f), radius, shadowBlur * 1.5f, black(0.5f));
        drawGlass(p, r, radius, 1, black(kGlassShadePanel));
        drawRim(p, r, radius, 0.8f);
      } else {
        // No panel: a soft dark haze the controls float in.
        float in = std::min(40.f, std::min(r.w, r.h) * 0.25f);
        p.shadow(r.inset(in), radius, 120, black(0.6f));
        p.shadow(r.inset(in * 1.5f), radius, 100, black(0.45f));
      }
      return;
  }
}

void drawPage(Painter& p, const Rect& page) {
  const Theme& th = theme();
  switch (gStyle) {
    case StyleId::Current: p.rect(page, 0, th.page); return;
    case StyleId::Ocean:
      p.gradient({page.x, page.y, page.w, kOceanMidY}, kOceanTop, kOceanMid, true);
      p.gradient({page.x, page.y + kOceanMidY, page.w, page.h - kOceanMidY}, kOceanMid, kOceanBottom, true);
      // Light from the surface far above, and its patches.
      p.shadow({page.x + page.w * 0.45f, page.y - 420, page.w * 0.7f, 560}, 280, 460, hex(0x3FD0DC24));
      return;
    case StyleId::Glass:
      drawGlass(p, page, kPageRadius, 1, black(kGlassShadePage));
      return;
    case StyleId::Tide:
      drawGlass(p, page, kPageRadius, 1, kTideWater.withAlpha(kTideWaterPage));
      // Light from the surface far above, under everything on the page.
      p.shadow({page.x + page.w * 0.3f, page.y - 460, page.w * 0.6f, 560}, 280, 460, kTideLight.withAlpha(0.06f));
      return;
    case StyleId::Floating:
      // A dark haze, deepest under the content and gone at the edges:
      // what is behind shows round it.
      p.shadow(page.inset(70), 120, 140, black(0.62f));
      p.shadow(page.inset(330), 260, 560, black(0.55f));
      return;
  }
}

void drawPageOver(Painter& p, const Rect& page) {
  if (gStyle == StyleId::Glass) {
    // Light caught on the glass toward the top left, over everything.
    p.shadow({page.x - 200, page.y - 360, page.w * 0.55f, 560}, 280, 520, white(0.05f));
    drawRim(p, page, kPageRadius, 1);
  }
  if (gStyle == StyleId::Tide) drawRim(p, page, kPageRadius, 1);
  if (gStyle == StyleId::Ocean) {
    // Patches of light through the water, faint over everything.
    for (auto& c : kCaustics)
      p.shadow({page.x + c[0], page.y + c[1], c[2], c[3]}, c[3] * 0.5f, c[3] * 0.9f, theme().glow.withAlpha(c[4] * 0.7f));
    p.stroke(page, 32, 1.5f, theme().glow.withAlpha(0.35f), theme().glow.withAlpha(0.06f));
  }
  if (pageSeeThrough()) p.keepInside(page, gStyle == StyleId::Ocean ? 32 : kPageRadius);
}

void drawPageVeil(Painter& p, const Rect& r, float a0, float a1, bool vertical) {
  const Theme& th = theme();
  switch (gStyle) {
    case StyleId::Current: p.gradient(r, th.page.withAlpha(a0), th.page.withAlpha(a1), vertical); return;
    case StyleId::Ocean: {
      // In two parts where it crosses the middle stop of the page.
      if (r.y < kOceanMidY && r.bottom() > kOceanMidY) {
        float t = (kOceanMidY - r.y) / r.h;
        float am = vertical ? lerpf(a0, a1, t) : 0;
        drawPageVeil(p, {r.x, r.y, r.w, kOceanMidY - r.y}, a0, vertical ? am : a1, vertical);
        drawPageVeil(p, {r.x, kOceanMidY, r.w, r.bottom() - kOceanMidY}, vertical ? am : a0, a1, vertical);
        return;
      }
      Color top = oceanAt(r.y), bottom = oceanAt(r.bottom());
      Color cs[4];
      if (vertical) {
        cs[0] = cs[1] = top.withAlpha(a0);
        cs[2] = cs[3] = bottom.withAlpha(a1);
      } else {
        cs[0] = top.withAlpha(a0);
        cs[1] = top.withAlpha(a1);
        cs[2] = bottom.withAlpha(a1);
        cs[3] = bottom.withAlpha(a0);
      }
      p.gradient(r, cs);
      return;
    }
    case StyleId::Glass: {
      // The page's glass again, fading in; artwork under it still glows
      // through a little.
      Color c0 = white(a0 * 0.9f), c1 = white(a1 * 0.9f);
      Color cs[4] = {c0, vertical ? c0 : c1, c1, vertical ? c1 : c0};
      const Backdrop& b = gBackdrop;
      if (b.texture && b.size.x > 0) {
        Vec2 o = p.offset();
        Rect uv{(r.x + o.x) / b.size.x, (r.y + o.y) / b.size.y, r.w / b.size.x, r.h / b.size.y};
        p.image(b.texture, r, cs, 0, uv, kGrain);
      } else {
        Color base = hex(0x15171CFF);
        Color bs[4] = {base.withAlpha(cs[0].a), base.withAlpha(cs[1].a), base.withAlpha(cs[2].a), base.withAlpha(cs[3].a)};
        p.gradient(r, bs);
      }
      Color sh[4];
      for (int i = 0; i < 4; ++i) sh[i] = black(kGlassShadePage * cs[i].a);
      p.gradient(r, sh);
      Color mk[4];
      for (int i = 0; i < 4; ++i) mk[i] = white(0.025f * cs[i].a);
      p.gradient(r, mk);
      return;
    }
    case StyleId::Tide: {
      // Dark water first, the page's glass only as it nears solid: what
      // fades under it darkens rather than turning milky.
      auto corners = [&](float k0, float k1, Color c, Color* out) {
        out[0] = c.withAlpha(k0);
        out[1] = c.withAlpha(vertical ? k0 : k1);
        out[2] = c.withAlpha(k1);
        out[3] = c.withAlpha(vertical ? k1 : k0);
      };
      Color sc[4];
      corners(a0, a1, kTideScrim, sc);
      p.gradient(r, sc);
      float g0 = std::pow(a0, 2.5f), g1 = std::pow(a1, 2.5f);
      if (g0 + g1 < 0.004f) return;
      Color cs[4];
      corners(g0, g1, white(1), cs);
      const Backdrop& b = gBackdrop;
      if (b.texture && b.size.x > 0) {
        Vec2 o = p.offset();
        Rect uv{(r.x + o.x) / b.size.x, (r.y + o.y) / b.size.y, r.w / b.size.x, r.h / b.size.y};
        p.image(b.texture, r, cs, 0, uv, kGrain);
      } else {
        Color bs[4];
        corners(g0, g1, hex(0x15171CFF), bs);
        p.gradient(r, bs);
      }
      Color tc[4];
      corners(g0 * kTideShade, g1 * kTideShade, black(1), tc);
      p.gradient(r, tc);
      corners(g0 * kTideWaterPage, g1 * kTideWaterPage, kTideWater, tc);
      p.gradient(r, tc);
      return;
    }
    case StyleId::Floating: {
      // Only a darkening: what is behind cannot be painted back.
      Color c0 = black(a0 * 0.55f), c1 = black(a1 * 0.55f);
      p.gradient(r, c0, c1, vertical);
      return;
    }
  }
}

bool fadesImages() { return gStyle == StyleId::Floating; }
bool scrimsImages() { return gStyle == StyleId::Tide; }
Color scrimColor() { return gStyle == StyleId::Tide ? kTideScrim : theme().page; }

// ---------------------------------------------------------------- states

void drawElevation(Painter& p, const Rect& r, float radius, float lift, bool rest) {
  const Theme& th = theme();
  float a = rest ? lerpf(th.restShadow.alpha, th.liftShadow.alpha, lift) : th.liftShadow.alpha * lift;
  float blur = rest ? lerpf(th.restShadow.blur, th.liftShadow.blur, lift) : th.liftShadow.blur;
  float dy = rest ? lerpf(th.restShadow.offsetY, th.liftShadow.offsetY, lift) : th.liftShadow.offsetY * lift;
  if (gStyle == StyleId::Ocean) oceanGlow(p, r, radius, lift);
  if (gStyle == StyleId::Tide) tideGlow(p, r, radius, lift);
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
  float a = th.focus.a * k * k;
  switch (gStyle) {
    case StyleId::Current:
    case StyleId::Floating:
      p.stroke(ring, radius + g, th.focusRingWidth, th.focus.withAlpha(a));
      return;
    case StyleId::Glass:
      p.stroke(ring.inset(-2), radius + g + 2, 6, white(0.16f * k * k));
      p.stroke(ring, radius + g, 2.5f, white(a));
      return;
    case StyleId::Ocean:
      p.stroke(ring.inset(-3), radius + g + 3, 8, th.glow.withAlpha(0.18f * k * k));
      p.stroke(ring, radius + g, 2.5f, th.focus.withAlpha(a));
      return;
    case StyleId::Tide:
      // A white ring in a glow of the accent.
      halo(p, ring, radius + g, 16, th.accent.withAlpha(0.45f * k * k));
      p.stroke(ring, radius + g, 2.5f, th.focus.withAlpha(a));
      return;
  }
}

void drawSurface(Painter& p, const Rect& r, float radius, float shadowBlur, bool popup) {
  drawPanel(p, r, radius, shadowBlur, popup);
}

// ---------------------------------------------------------------- controls

float controlRadius(float h, bool round) {
  if (round) return h * 0.5f;
  switch (gStyle) {
    case StyleId::Ocean: return std::min(h * 0.5f, 16.f);
    case StyleId::Floating: return std::min(h * 0.5f, 18.f);
    default: return h * 0.5f;
  }
}

ControlPaint drawControl(Painter& p, const Rect& r, float radius, const Look& k, ControlKind kind, bool selected,
                         bool enabled) {
  const Theme& th = theme();
  ControlPaint cp;
  cp.fg = enabled ? th.text : th.textFaint;
  float lift = k.lift;
  switch (gStyle) {
    case StyleId::Current:
      break;  // the widgets draw it themselves

    case StyleId::Glass: {
      if (kind != ControlKind::Tab && lift > 0.003f) {
        p.shadow(r.offset(0, 8 * lift), radius, 24, black(0.28f * lift));
        p.shadow(r, radius, 20, white(0.10f * lift));
      }
      if (kind == ControlKind::Primary || kind == ControlKind::Chosen) {
        Color base = mix(th.accent, Color{0, 0, 0, 1}, 0.34f);
        Color top = mix(base, th.accent, 0.35f + 0.35f * lift);
        p.rect(r, radius, top.withAlpha(0.92f), base.withAlpha(0.88f));
        drawRim(p, r, radius, 0.9f + 0.4f * lift);
        cp.fg = white(1);
      } else if (kind == ControlKind::Tab) {
        float f = selected ? 0.16f + 0.06f * lift : 0.10f * lift;
        glassPlatter(p, r, radius, f, selected ? 0.75f + 0.25f * lift : 0.7f * lift);
        cp.fg = mix(selected ? th.text : th.textDim, th.text, lift);
      } else if (kind == ControlKind::Quiet) {
        glassPlatter(p, r, radius, 0.14f * lift, lift);
      } else {
        glassPlatter(p, r, radius, 0.09f + 0.19f * lift, 0.55f + 0.6f * lift);
      }
      drawSheen(p, r, radius, lift * 0.6f);
      drawFlash(p, r, radius, k.press);
      drawFocusRing(p, r, radius, k.focus);
      break;
    }

    case StyleId::Ocean: {
      if (kind != ControlKind::Tab) oceanGlow(p, r, radius, lift);
      if (kind == ControlKind::Primary) {
        p.rect(r, radius, mix(hex(0x46D8E0FF), hex(0x8CEEF2FF), lift), mix(hex(0x1C9FB4FF), hex(0x33BFD0FF), lift));
        p.rect({r.x, r.y, r.w, r.h * 0.5f}, radius, white(0.18f), white(0));
        cp.fg = th.textOnPrimary;
      } else if (kind == ControlKind::Chosen) {
        p.rect(r, radius, mix(th.accent, white(1), 0.15f * lift));
        cp.fg = th.textOnAccent;
      } else if (kind == ControlKind::Tab) {
        cp.fg = mix(selected ? th.text : th.textDim, th.text, lift);
        float bar = selected ? 1.f : 0.45f * lift;
        if (bar > 0.003f) {
          Rect u{r.x + 18, r.bottom() - 6, r.w - 36, 3};
          p.shadow(u, 1.5f, 12, th.glow.withAlpha(0.55f * bar));
          p.rect(u, 1.5f, th.glow.withAlpha(bar));
        }
      } else {
        float fill = kind == ControlKind::Quiet ? lift : 1.f;
        if (fill > 0.003f) {
          Color top = mix(hex(0x17395AFF), hex(0x1D4A6CFF), lift), bottom = mix(hex(0x102B42FF), hex(0x163A56FF), lift);
          p.rect(r, radius, top.withAlpha(fill), bottom.withAlpha(fill));
        }
        oceanEdge(p, r, radius, lift, kind == ControlKind::Quiet ? 0.f : 0.2f);
      }
      drawFlash(p, r, radius, k.press);
      drawFocusRing(p, r, radius, k.focus);
      break;
    }

    case StyleId::Tide: {
      // Neutral glass, Play included; hover and focus glow round it.
      if (kind != ControlKind::Tab) tideGlow(p, r, radius, lift);
      if (kind == ControlKind::Primary || kind == ControlKind::Secondary || kind == ControlKind::Chosen)
        p.shadow(r.offset(0, 5 + 4 * lift), radius, 16 + 8 * lift, black(0.24f + 0.08f * lift));
      if (kind == ControlKind::Primary) {
        glassPlatter(p, r, radius, 0.19f + 0.04f * lift, 1.1f + 0.3f * lift);
        cp.fg = white(1);
      } else if (kind == ControlKind::Chosen) {
        glassPlatter(p, r, radius, 0.22f + 0.04f * lift, 1.f);
        cp.fg = white(1);
      } else if (kind == ControlKind::Tab) {
        cp.fg = mix(selected ? th.text : th.textDim, th.text, lift);
        Rect u{r.x + 18, r.bottom() - 6, r.w - 36, 3};
        if (selected) {
          p.shadow(u, 1.5f, 12, th.accent.withAlpha(0.6f));
          p.rect(u, 1.5f, th.accent);
        } else if (lift > 0.003f) {
          p.rect(u, 1.5f, white(0.45f * lift));
        }
      } else if (kind == ControlKind::Quiet) {
        glassPlatter(p, r, radius, 0.08f * lift, 0.9f * lift);
      } else {
        glassPlatter(p, r, radius, 0.08f + 0.03f * lift, 0.55f + 0.5f * lift);
      }
      drawFlash(p, r, radius, k.press);
      drawFocusRing(p, r, radius, k.focus);
      break;
    }

    case StyleId::Floating: {
      if (kind != ControlKind::Tab) floatingBacking(p, r, radius, lift);
      else if (lift > 0.003f) floatingBacking(p, r, radius, lift * 0.8f);
      if (kind == ControlKind::Primary) {
        cp.iconDisc = th.accent;
        cp.iconOnDisc = th.textOnAccent;
        cp.fg = th.text;
      } else if (kind == ControlKind::Chosen) {
        cp.fg = th.accent;
      } else if (kind == ControlKind::Tab) {
        cp.fg = mix(selected ? th.text : th.textDim, th.text, lift);
        if (selected) p.rect({r.center().x - 12, r.bottom() - 7, 24, 3}, 1.5f, th.accent);
      } else {
        cp.fg = enabled ? mix(hex(0xECEEF1FF), th.text, lift) : th.textFaint;
      }
      drawFlash(p, r, radius, k.press);
      drawFocusRing(p, r, radius, k.focus);
      break;
    }
  }
  return cp;
}

void drawTileBack(Painter& p, const Rect& r, float radius, const Look& k) {
  const Theme& th = theme();
  switch (gStyle) {
    case StyleId::Current:
      drawElevation(p, r, radius, k.lift);
      p.rect(r, radius, mix(th.tile, th.controlHover, k.lift));
      drawSheen(p, r, radius, k.lift);
      break;
    case StyleId::Glass:
      if (k.lift > 0.003f) p.shadow(r.offset(0, 10 * k.lift), radius, 28, black(0.3f * k.lift));
      glassPlatter(p, r, radius, 0.07f + 0.10f * k.lift, 0.5f + 0.5f * k.lift);
      drawSheen(p, r, radius, k.lift * 0.6f);
      break;
    case StyleId::Ocean:
      oceanGlow(p, r, radius, k.lift);
      p.rect(r, radius, mix(hex(0x123049FF), hex(0x1A4363FF), k.lift), mix(hex(0x0D243AFF), hex(0x133752FF), k.lift));
      oceanEdge(p, r, radius, k.lift, 0.14f);
      break;
    case StyleId::Tide:
      tideGlow(p, r, radius, k.lift);
      glassPlatter(p, r, radius, 0.06f + 0.03f * k.lift, 0.45f + 0.5f * k.lift);
      break;
    case StyleId::Floating:
      floatingBacking(p, r, radius, k.lift);
      break;
  }
  drawFlash(p, r, radius, k.press);
  drawFocusRing(p, r, radius, k.focus);
}

Color wellColor(bool on, float lift) {
  const Theme& th = theme();
  return on ? th.accent : mix(th.well, th.wellHover, lift);
}

void drawRowHighlight(Painter& p, const Rect& r, float radius, const Look& k) {
  const Theme& th = theme();
  float lift = k.lift;
  switch (gStyle) {
    case StyleId::Current:
      if (lift > 0.002f) {
        drawElevation(p, r, radius, lift * 0.8f);
        p.rect(r, radius, mix(th.group, th.rowHover, lift));
        drawSheen(p, r, radius, lift * 0.6f);
      }
      break;
    case StyleId::Glass:
      if (lift > 0.002f) {
        p.shadow(r.offset(0, 6 * lift), radius, 20, black(0.22f * lift));
        glassPlatter(p, r, radius, 0.12f * lift, 0.85f * lift);
      }
      break;
    case StyleId::Ocean:
      if (lift > 0.002f) {
        oceanGlow(p, r, radius, lift * 0.8f);
        p.rect(r, radius, th.rowHover.withAlpha(lift));
        oceanEdge(p, r, radius, lift);
      }
      break;
    case StyleId::Tide:
      if (lift > 0.002f) {
        tideGlow(p, r, radius, lift * 0.7f);
        glassPlatter(p, r, radius, 0.07f * lift, 0.8f * lift);
      }
      break;
    case StyleId::Floating:
      floatingBacking(p, r, radius, lift);
      break;
  }
  drawFlash(p, r, radius, k.press);
  drawFocusRing(p, r, radius, k.focus);
}

void drawGroupBack(Painter& p, const Rect& r, float radius) {
  const Theme& th = theme();
  switch (gStyle) {
    case StyleId::Current: p.rect(r, radius, th.group); break;
    case StyleId::Glass: glassPlatter(p, r, radius, 0.06f, 0.45f); break;
    case StyleId::Tide:
      // Cool, not white: a grey group would turn the water milky.
      p.rect(r, radius, kTideLight.withAlpha(0.05f), kTideLight.withAlpha(0.025f));
      drawRim(p, r, radius, 0.4f);
      break;
    case StyleId::Ocean:
      p.rect(r, radius, hex(0x0F2840FF), hex(0x0A1F32FF));
      p.stroke(r, radius, 1.5f, th.glow.withAlpha(0.20f), th.glow.withAlpha(0.06f));
      break;
    case StyleId::Floating: break;
  }
}

bool switchToggles() { return gStyle != StyleId::Current; }

float drawSwitch(Painter& p, Vec2 rc, bool on, float lift) {
  const Theme& th = theme();
  switch (gStyle) {
    case StyleId::Current: return 0;
    case StyleId::Glass:
    case StyleId::Tide: {
      float w = 64, h = 38;
      Rect t{rc.x - w, rc.y - h * 0.5f, w, h};
      if (on)
        p.rect(t, h * 0.5f, th.accent);
      else
        p.rect(t, h * 0.5f, white(0.16f + 0.06f * lift));
      drawRim(p, t, h * 0.5f, 0.7f);
      Vec2 c{on ? t.right() - h * 0.5f : t.x + h * 0.5f, rc.y};
      p.shadow({c.x - 14, c.y - 12, 28, 28}, 14, 8, black(0.3f));
      p.circle(c, 15, white(1));
      return w;
    }
    case StyleId::Ocean: {
      float w = 62, h = 34;
      Rect t{rc.x - w, rc.y - h * 0.5f, w, h};
      p.rect(t, h * 0.5f, on ? th.accent.withAlpha(0.28f) : hex(0x0C2236FF));
      p.stroke(t, h * 0.5f, 1.5f, on ? th.accent : th.glow.withAlpha(0.28f + 0.4f * lift));
      Vec2 c{on ? t.right() - h * 0.5f : t.x + h * 0.5f, rc.y};
      if (on) p.shadow({c.x - 11, c.y - 11, 22, 22}, 11, 16, th.accent.withAlpha(0.7f));
      p.circle(c, 11, on ? th.accent : hex(0x6E8CA0FF));
      return w;
    }
    case StyleId::Floating: {
      float w = 54, h = 32;
      Rect t{rc.x - w, rc.y - h * 0.5f, w, h};
      if (on)
        p.rect(t, h * 0.5f, th.accent);
      else
        p.stroke(t, h * 0.5f, 2, white(0.6f + 0.3f * lift));
      Vec2 c{on ? t.right() - h * 0.5f : t.x + h * 0.5f, rc.y};
      p.circle(c, on ? 11 : 9, on ? th.textOnAccent : white(0.9f));
      return w;
    }
  }
  return 0;
}

// ---------------------------------------------------------------- cards

void drawCardUnder(Painter& p, const Rect& r, float radius, const Look& k, const Rect& cell) {
  float lift = k.lift;
  switch (gStyle) {
    case StyleId::Current: drawElevation(p, r, radius, lift); break;
    case StyleId::Glass:
    case StyleId::Tide: drawElevation(p, r, radius, lift, true); break;
    case StyleId::Ocean:
      p.shadow(r.offset(0, 6), radius, 18, black(0.45f));
      oceanGlow(p, r, radius, lift);
      break;
    case StyleId::Floating:
      if (lift > 0.003f) {
        Rect back = cell.inset(-16);
        float br = radius + 10;
        p.shadow(back.offset(0, 14 * lift), br, 36, black(0.3f * lift));
        drawGlass(p, back, br, lift, black(0.1f));
        drawRim(p, back, br, 0.9f * lift);
      }
      drawElevation(p, r, radius, lift, true);
      break;
  }
}

void drawCardOver(Painter& p, const Rect& r, float radius, const Look& k) {
  const Theme& th = theme();
  float lift = k.lift;
  switch (gStyle) {
    case StyleId::Current:
    case StyleId::Floating:
      drawSheen(p, r, radius, lift);
      break;
    case StyleId::Glass:
      drawSheen(p, r, radius, lift);
      p.stroke(r, radius, 1.5f, white(0.30f + 0.4f * lift), white(0.05f + 0.1f * lift));
      break;
    case StyleId::Tide:
      // No sheen: artwork stays as it is. A thin lit edge, brighter lifted.
      p.stroke(r, radius, 1.5f, white(0.16f + 0.45f * lift), white(0.03f + 0.12f * lift));
      break;
    case StyleId::Ocean:
      drawSheen(p, r, radius, lift);
      if (lift > 0.003f) p.stroke(r, radius, 2, th.glow.withAlpha(0.95f * lift), th.glow.withAlpha(0.5f * lift));
      break;
  }
  drawFlash(p, r, radius, k.press);
}

}  // namespace mt::ui
