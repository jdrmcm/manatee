// Colors, sizes and spacing shared by all UI. One place to tune the look.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "gfx/painter.h"

namespace mt::ui {

struct Theme {
  // Surfaces
  // Blending happens in linear light, where a little transparency shows a
  // lot of what is behind. Keep panels close to opaque.
  Color panel = Color::hex(0x15171BFF);
  Color panelBorder = Color::hex(0xFFFFFF14);
  Color shadow = Color::hex(0x00000070);
  Color popup = Color::hex(0x1B1E23FF);

  // Text
  Color text = Color::hex(0xF2F4F7FF);
  Color textDim = Color::hex(0x9AA3AEFF);
  Color textOnFocus = Color::hex(0x101215FF);

  // States
  Color hover = Color::hex(0xFFFFFF1A);
  Color press = Color::hex(0xFFFFFF2E);
  Color focus = Color::hex(0xF4F5F7FF);

  // Accent, set at run time from the options below (setAccent). Use it
  // sparingly: progress, the marked item, the confirm key, a live state.
  Color accent = Color::hex(0x9C9CF5FF);
  Color accentPressed = Color::hex(0x8080C9FF);  // the accent under a press
  Color accentDim = Color::hex(0x5A5C8CFF);      // a quieter accent: waiting, queued
  Color accentSurface = Color::hex(0x2A2D47FF);  // a fill tinted with the accent
  Color textOnAccent = Color::hex(0x101215FF);

  // Scrub bar
  Color track = Color::hex(0xFFFFFF33);
  Color trackFill = Color::hex(0xF4F5F7FF);
  Color trackBuffered = Color::hex(0xFFFFFF55);

  // Metrics, in panel pixels
  float radiusPanel = 28;
  float radiusItem = 14;
  float space1 = 4, space2 = 8, space3 = 12, space4 = 16, space5 = 24, space6 = 32;
  int textSmall = 20, textBody = 24, textTitle = 28;
  float buttonSize = 64;
  float focusScale = 1.08f;
};

const Theme& theme();

// The accent colors offered in Settings. Each is light enough to read on
// the dark pages and to carry dark text.
struct AccentOption {
  const char* id;    // saved in the settings file (ui.accent)
  const char* name;  // shown
  uint32_t rgba;
};
const std::vector<AccentOption>& accentOptions();
constexpr const char* kDefaultAccent = "iris";
// Sets the accent and its shades. An unknown id sets the default. Panels
// need a redraw afterwards.
void setAccent(const std::string& id);
const std::string& accentId();
// The accent and its shades for one base color.
void deriveAccent(Theme& t, Color base);
// WCAG contrast ratio of two opaque sRGB colors (1 to 21).
float contrast(Color a, Color b);

}  // namespace mt::ui
