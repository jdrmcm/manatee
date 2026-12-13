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
  // Surfaces. Pages and panels are glass (ui/style.cpp): these opaque
  // shades stand in where there is no backdrop and set the text contrast.
  Color page = Color::hex(0x07131DFF);
  Color panel = Color::hex(0x0B1A27FF);
  Color panelTop = Color::hex(0x102334FF);
  Color popup = Color::hex(0x0E1F2EFF);
  Color shadow = Color::hex(0x00050ACCU);
  // A grouped list (Settings) on the page, and the hairline between rows.
  Color group = Color::hex(0xFFFFFF0D);
  Color separator = Color::hex(0xBFE6F01AU);
  Color placeholder = Color::hex(0x9FD8E614U);  // artwork not loaded yet

  // Text
  Color text = Color::hex(0xFFFFFFFF);
  Color textDim = Color::hex(0xBAC8D2FF);
  Color textFaint = Color::hex(0x8697A5FF);
  Color danger = Color::hex(0xF08A80FF);  // sign out, remove
  // A button that quits: red glass, brighter under the ray.
  Color dangerFill = Color::hex(0xC7463ADEU);
  Color dangerFillHover = Color::hex(0xE0584AF2U);
  // A Quit held down fills with this, left to right.
  Color dangerHoldFill = Color::hex(0xFF8F80FFU);

  // Controls: glass that glows under the ray.
  Color control = Color::hex(0xFFFFFF14);
  Color controlHover = Color::hex(0xFFFFFF24);
  Color tile = Color::hex(0xFFFFFF12);       // a tile at rest (the view menu)
  Color rowHover = Color::hex(0xFFFFFF14);   // a list row under the ray
  Color well = Color::hex(0xFFFFFF24);       // the round well behind a tile's icon
  Color wellHover = Color::hex(0xFFFFFF3D);
  Color chip = Color::hex(0xFFFFFF24);        // a badge (4K, Dolby Vision)
  Color chipBorder = Color::hex(0xFFFFFF8C);  // the rating's outline
  Color textMeta = Color::hex(0xE3EAEFFF);    // facts on a detail page
  Color textCopy = Color::hex(0xD3DDE4FF);    // an overview, a biography
  Color textCard = Color::hex(0xE6EDF1FF);    // a card's title at rest
  Color glow = Color::hex(0xA6E8F2FF);        // the light round a lifted item
  // States. Hover (the ray) is the main highlight: a lift and a glow.
  // Keyboard and stick focus add a white ring in a glow of the accent; a
  // press dips and brightens for a moment.
  Color hover = Color::hex(0xFFFFFF1A);
  Color focus = Color::hex(0xFFFFFFF2);  // the focus ring
  Color sheen = Color::hex(0xFFFFFF1A);  // top of the sheen on a lifted surface
  Color flash = Color::hex(0xFFFFFF38);  // the brightening of a press

  // Accent, set at run time from the options below (setAccent). Use it
  // sparingly: progress, the chosen value, the confirm key, a live state.
  Color accent = Color::hex(0x4FC7B6FF);
  Color accentPressed = Color::hex(0x3F9F92FF);  // the accent under a press
  Color accentDim = Color::hex(0x2E7468FF);      // a quieter accent: waiting, queued
  Color accentSurface = Color::hex(0x1A3D3AFF);  // a fill tinted with the accent
  Color textOnAccent = Color::hex(0x101215FF);

  // Scrub bar
  Color track = Color::hex(0xFFFFFF38);
  Color trackFill = Color::hex(0xF4F5F7FF);
  Color trackBuffered = Color::hex(0xFFFFFF66);
  Color chapterMark = Color::hex(0x0000008CU);  // the gap cut at a chapter

  // Corner radii, in panel pixels.
  float radiusPanel = 40;  // player panels, popups
  float radiusCard = 22;   // artwork cards, groups
  float radiusItem = 18;   // rows, tiles
  // Spacing steps.
  float space1 = 4, space2 = 8, space3 = 12, space4 = 16, space5 = 24, space6 = 32, space7 = 48;
  int textSmall = type::kCaption, textBody = type::kBody, textTitle = type::kTitle;
  float buttonSize = 64;  // a round icon button
  float rowHeight = 84;   // a list row on a page
  // Scale at full hover or focus: cards lift the most, rows the least.
  float liftCard = 1.05f, liftButton = 1.04f, liftRow = 1.012f;
  float pressDip = 0.04f;  // how far a press shrinks a control
  float focusScale = 1.05f;
  float focusRingWidth = 2.5f, focusRingGap = 4;

  Elevation restShadow{18, 6, 0.40f};
  Elevation liftShadow{40, 16, 0.55f};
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
constexpr const char* kDefaultAccent = "lagoon";
// Sets the accent and its shades. An unknown id sets the default. Panels
// need a redraw afterwards.
void setAccent(const std::string& id);
const std::string& accentId();
// The accent and its shades for one base color.
void deriveAccent(Theme& t, Color base);
// WCAG contrast ratio of two opaque sRGB colors (1 to 21).
float contrast(Color a, Color b);

}  // namespace mt::ui
