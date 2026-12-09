// The look of the whole UI as one of a few styles, picked at start-up
// (MATINEE_STYLE). The tokens in theme.h hold the values; these functions
// hold the drawing that differs between styles: surfaces, the page,
// controls, rows, cards, switches and the hover, focus and press states.
// docs/ui.md describes each style.
#pragma once

#include <string>

#include "gfx/painter.h"

namespace mt::ui {

struct Look;

enum class StyleId {
  Current,   // calm dark surfaces, light pills
  Glass,     // frosted glass over the environment, lit edges
  Ocean,     // deep navy and teal, glows for hover and focus
  Floating,  // no panels: things float, glass only under the ray
  Tide,      // Glass tinted deep sea, glows for hover and focus
};

StyleId style();
const char* styleName(StyleId s);
// Parses "current", "glass", "ocean", "floating" or "tide". False otherwise.
bool parseStyle(const std::string& name, StyleId& out);
// Sets the style and its tokens. Call before any UI is built: widgets
// copy some tokens when they are made.
void setStyle(StyleId s);
// The accent a style starts with when Settings has none.
const char* defaultAccentFor(StyleId s);

// The screen layer blends while it shows pages: they have round corners,
// and Glass and Floating show what is behind them.
bool pageSeeThrough();
// Panels draw glass from the blurred environment behind them.
bool usesBackdrop();

// The environment behind the panel being drawn, blurred, as a texture
// covering the panel (`size` in panel pixels). Set by the app around each
// panel's render; empty when there is none (no environment, or a panel
// the app does not track).
struct Backdrop {
  unsigned texture = 0;
  Vec2 size;
};
void setBackdrop(const Backdrop& b);
const Backdrop& backdrop();

// ---------------------------------------------------------------- type

// Text roles whose treatment differs between styles. Labels pick theirs
// from the size and weight they are made with.
enum class TextRole { Plain, Hero, Title, Section, GroupHeading, Caption };
struct TypeLook {
  int px;
  FontWeight weight;
  bool upper = false;
  float tracking = 0;  // extra pixels after each character
  Color color;
};
TypeLook typeFor(TextRole role, int px, FontWeight weight, Color color);
// Upper case for ASCII letters; leaves other text alone.
std::string upperAscii(const std::string& s);
// Spreads shaped text by `tracking` pixels per glyph.
void applyTracking(ShapedText& t, float tracking);

// The soft shadow under text, alpha 0 for none.
Color textShadow();

// ---------------------------------------------------------------- surfaces

// A panel or popup surface. `shadowBlur` 0 for none.
void drawPanel(Painter& p, const Rect& r, float radius, float shadowBlur, bool popup);
// The whole page behind the browser's screens.
void drawPage(Painter& p, const Rect& page);
// Over everything on the page: Glass's lit edge, and the rounded corners.
void drawPageOver(Painter& p, const Rect& page);
// Part of the page drawn again over something, faded from `a0` to `a1`
// (top to bottom, or left to right). Where the page shows the world
// behind, nothing can cover what is under it, so this draws nothing; see
// fadesImages().
void drawPageVeil(Painter& p, const Rect& r, float a0, float a1, bool vertical);
// True when artwork behind a page fades out by its own alpha instead of
// under a veil.
bool fadesImages();
// True when artwork behind a page keeps its color and only darkens where
// text sits (Tide): a dark scrim from the text side, no frost over it.
bool scrimsImages();
// The color of that scrim.
Color scrimColor();
// Frosted glass from the backdrop: blurred world, a tint and grain.
// `strength` 0..1 fades all of it.
void drawGlass(Painter& p, const Rect& r, float radius, float strength, Color tint);
// The lit rim of a glass shape: brighter along the top.
void drawRim(Painter& p, const Rect& r, float radius, float strength);

// ---------------------------------------------------------------- controls

enum class ControlKind {
  Primary,    // the main action (Play)
  Secondary,  // other actions, filter pills
  Quiet,      // bare until pointed at (transport, track buttons)
  Tab,        // a tab: bare until chosen or pointed at
  Chosen,     // the chosen one of a set, or a switch that is on
};
struct ControlPaint {
  Color fg;                          // icon and label
  Color iconDisc{0, 0, 0, 0};        // a disc behind the icon (Floating's Play)
  Color iconOnDisc{0, 0, 0, 0};
};
// The corner radius of a control `h` tall.
float controlRadius(float h, bool round);
// Draws the control's back and states into `r` and returns the colors for
// what goes on it. `selected` marks a chosen tab.
ControlPaint drawControl(Painter& p, const Rect& r, float radius, const Look& k, ControlKind kind,
                         bool selected, bool enabled);

// A tile on the view menu: its back and states.
void drawTileBack(Painter& p, const Rect& r, float radius, const Look& k);
// The round well behind a tile's icon.
Color wellColor(bool on, float lift);

// A row's highlight under the ray or focus (lists, grouped rows).
void drawRowHighlight(Painter& p, const Rect& r, float radius, const Look& k);
// The surface behind a group of rows.
void drawGroupBack(Painter& p, const Rect& r, float radius);
// Toggles show a switch instead of On or Off.
bool switchToggles();
// A switch centered at `c`; returns its width.
float drawSwitch(Painter& p, Vec2 rightCenter, bool on, float lift);

// ---------------------------------------------------------------- cards

// Under the artwork: shadow or glow, and Floating's glass behind the
// whole cell (`cell`: artwork and the text under it).
void drawCardUnder(Painter& p, const Rect& r, float radius, const Look& k, const Rect& cell);
// Over the artwork: rim, sheen, press and focus.
void drawCardOver(Painter& p, const Rect& r, float radius, const Look& k);

}  // namespace mt::ui
