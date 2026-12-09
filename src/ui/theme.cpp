#include "ui/theme.h"

#include <cmath>
#include <utility>

namespace mt::ui {

namespace {

const AccentOption& optionFor(const std::string& id) {
  for (auto& o : accentOptions())
    if (id == o.id) return o;
  return optionFor(kDefaultAccent);
}

Theme& mutableTheme() {
  static Theme t = [] {
    Theme x;
    deriveAccent(x, Color::hex(optionFor(kDefaultAccent).rgba));
    return x;
  }();
  return t;
}

std::string& currentId() {
  static std::string id = kDefaultAccent;
  return id;
}

float luminance(Color c) {
  auto lin = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
  return 0.2126f * lin(c.r) + 0.7152f * lin(c.g) + 0.0722f * lin(c.b);
}

}  // namespace

const Theme& theme() { return mutableTheme(); }

const std::vector<AccentOption>& accentOptions() {
  // Soft, light tones: none is a pure primary, and all hold up next to the
  // white focus and in a dim room.
  static const std::vector<AccentOption> v = {
      {"iris", "Iris", 0x9C9CF5FF},   {"glacier", "Glacier", 0x78B4F0FF}, {"lagoon", "Lagoon", 0x4FC7B6FF},
      {"sage", "Sage", 0x95CC8FFF},   {"honey", "Honey", 0xE2BC6AFF},     {"coral", "Coral", 0xF0937EFF},
      {"rose", "Rose", 0xEE8FABFF},   {"orchid", "Orchid", 0xC795E6FF},   {"silver", "Silver", 0xB9C3D1FF},
  };
  return v;
}

float contrast(Color a, Color b) {
  float la = luminance(a), lb = luminance(b);
  if (la < lb) std::swap(la, lb);
  return (la + 0.05f) / (lb + 0.05f);
}

void deriveAccent(Theme& t, Color base) {
  base.a = 1;
  t.accent = base;
  t.accentPressed = mix(base, Color{0, 0, 0, 1}, 0.18f);
  t.accentDim = mix(base, Color::hex(0x0D0F13FF), 0.45f);
  t.accentSurface = mix(base, Color::hex(0x1B1E23FF), 0.8f);
  // Dark text where it reads better (on all of today's options), else white.
  Color dark = Color::hex(0x101215FF), light = Color::hex(0xFFFFFFFF);
  t.textOnAccent = contrast(t.accentPressed, dark) >= contrast(t.accentPressed, light) ? dark : light;
}

void setAccent(const std::string& id) {
  const AccentOption& pick = optionFor(id);
  deriveAccent(mutableTheme(), Color::hex(pick.rgba));
  currentId() = pick.id;
}

const std::string& accentId() { return currentId(); }

}  // namespace mt::ui
