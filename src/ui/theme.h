// Design tokens shared by all UI: colors, corner radii, spacing, type
// sizes, elevation and timing. One place to tune the look; docs/ui.md
// describes them and the widgets built on them.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "gfx/painter.h"

namespace mt::ui {

// Type sizes in panel pixels. Pages are 1920 px wide; at the smallest
// screen the UI keeps about 26 px per degree, so 20 px is the floor for
// panels and 21 px for pages (docs/architecture.md, Comfort).
namespace type {
constexpr int kCaption = 20;   // panels: values and captions
constexpr int kBody = 24;      // panels: labels and list rows
constexpr int kTitle = 28;     // panels: a notice, a picker's title
// Pages.
constexpr int kPageHero = 64;  // a title without a logo
constexpr int kPageTitle = 52; // a page's own title
constexpr int kSection = 30;   // a row or section heading
constexpr int kPageBody = 26;  // list rows, synopsis
constexpr int kPageMeta = 24;  // values, chips, secondary lines
constexpr int kPageSmall = 21; // notes under a group
}  // namespace type

// Durations in seconds and the decay times the Smoothed values use. A
// Smoothed value covers ~95% of its way in three time constants, so a tau
// of 0.06 settles in about 0.18 s. No overshoot anywhere.
namespace motion {
constexpr float kHoverTau = 0.055f;   // hover lift and sheen
constexpr float kFocusTau = 0.06f;    // keyboard focus ring and lift
constexpr float kPressTau = 0.035f;   // held press
constexpr float kPulse = 0.24f;       // a press's pulse after release, in and out
constexpr float kPulseIn = 0.05f;     // of which the dip takes this long
constexpr float kPage = 0.26f;        // page transitions
constexpr float kFade = 0.22f;        // artwork fade-in
}  // namespace motion

// How far a thing stands off the page: a soft shadow under it.
struct Elevation {
  float blur, offsetY, alpha;
};

struct Theme {
  // Surfaces. Blending happens in linear light, where a little
  // transparency shows a lot of what is behind: panels stay opaque. They
  // run from `panelTop` down to `panel` for a frosted look, with a
  // hairline border.
  Color page = Color::hex(0x0B0C10FF);
  Color panel = Color::hex(0x17181DFF);
  Color panelTop = Color::hex(0x23252BFF);
  Color panelBorder = Color::hex(0xFFFFFF17);
  Color popup = Color::hex(0x1D1F24FF);
  Color popupTop = Color::hex(0x282A31FF);
  Color shadow = Color::hex(0x00000080);
  // A grouped list (Settings) on the page, and the hairline between rows.
  Color group = Color::hex(0x17191EFF);
  Color separator = Color::hex(0xFFFFFF12);
  Color placeholder = Color::hex(0x1E2026FF);  // artwork not loaded yet

  // Text
  Color text = Color::hex(0xF2F3F5FF);
  Color textDim = Color::hex(0x979CA6FF);
  Color textFaint = Color::hex(0x6B707AFF);
  Color textOnPrimary = Color::hex(0x0E0F12FF);
  Color textOnFocus = Color::hex(0x0E0F12FF);  // dark text on a light fill
  Color danger = Color::hex(0xF08A80FF);       // sign out, remove

  // Controls. A secondary control is a quiet frosted fill that brightens
  // under the ray; a primary one is light with dark text.
  Color control = Color::hex(0xFFFFFF0F);
  Color controlHover = Color::hex(0xFFFFFF33);
  Color tile = Color::hex(0xFFFFFF0F);  // a tile at rest (the view menu)
  Color primary = Color::hex(0xE8EAEEFF);
  Color primaryHover = Color::hex(0xFFFFFFFF);
  Color rowHover = Color::hex(0x2A2D34FF);  // a list row under the ray
  Color well = Color::hex(0xFFFFFF1F);       // the round well behind a tile's icon
  Color wellHover = Color::hex(0xFFFFFF2E);
  Color chip = Color::hex(0xFFFFFF26);        // a badge (4K, Dolby Vision)
  Color chipBorder = Color::hex(0xFFFFFF80);  // the rating's outline
  Color textMeta = Color::hex(0xD3D8DFFF);    // facts on a detail page
  Color textCard = Color::hex(0xD5DAE1FF);    // a card's title at rest
  Color glow = Color::hex(0xFFFFFF00);        // Ocean: the light around a lifted item
  // States. Hover (the ray) is the main highlight: a lift, a brighter
  // fill and a sheen. Keyboard and stick focus add a thin ring; a press
  // dips and brightens for a moment.
  Color hover = Color::hex(0xFFFFFF1A);
  Color focus = Color::hex(0xFFFFFFD9);  // the focus ring
  Color sheen = Color::hex(0xFFFFFF1F);  // top of the sheen on a lifted card
  Color flash = Color::hex(0xFFFFFF33);  // the brightening of a press

  // Accent, set at run time from the options below (setAccent). Use it
  // sparingly: progress, the chosen value, the confirm key, a live state.
  Color accent = Color::hex(0x9C9CF5FF);
  Color accentPressed = Color::hex(0x8080C9FF);  // the accent under a press
  Color accentDim = Color::hex(0x5A5C8CFF);      // a quieter accent: waiting, queued
  Color accentSurface = Color::hex(0x2A2D47FF);  // a fill tinted with the accent
  Color textOnAccent = Color::hex(0x101215FF);

  // Scrub bar
  Color track = Color::hex(0xFFFFFF33);
  Color trackFill = Color::hex(0xF4F5F7FF);
  Color trackBuffered = Color::hex(0xFFFFFF55);
  Color chapterMark = Color::hex(0x17181DFF);  // the gap cut at a chapter

  // Corner radii, in panel pixels.
  float radiusPanel = 36;  // player panels, popups
  float radiusCard = 18;   // artwork cards, groups
  float radiusItem = 14;   // rows, tiles
  // Spacing steps.
  float space1 = 4, space2 = 8, space3 = 12, space4 = 16, space5 = 24, space6 = 32, space7 = 48;
  int textSmall = type::kCaption, textBody = type::kBody, textTitle = type::kTitle;
  float buttonSize = 64;  // a round icon button
  float rowHeight = 84;   // a list row on a page
  // Scale at full hover or focus: cards lift the most, rows the least.
  float liftCard = 1.06f, liftButton = 1.05f, liftRow = 1.012f;
  float pressDip = 0.04f;  // how far a press shrinks a control
  float focusScale = 1.05f;
  float focusRingWidth = 2.5f, focusRingGap = 4;

  Elevation restShadow{14, 4, 0.35f};
  Elevation liftShadow{36, 14, 0.6f};
};

const Theme& theme();
// For the style to fill in (ui/style.cpp).
Theme& editableTheme();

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
