// How the UI draws its surfaces, controls, rows, cards and switches, and
// the hover, focus and press states: glass with deep sea water in it. The
// tokens in theme.h hold the values; docs/ui.md describes the look.
#pragma once

#include <string>

#include "gfx/painter.h"

namespace mt::ui {

struct Look;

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

// Text roles drawn differently from plain text. Labels pick theirs from
// the size and weight they are made with.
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

// ---------------------------------------------------------------- surfaces

// A panel or popup surface. `shadowBlur` 0 for none.
void drawPanel(Painter& p, const Rect& r, float radius, float shadowBlur, bool popup);
// The whole page behind the browser's screens.
void drawPage(Painter& p, const Rect& page);
// Over everything on the page: the lit rim, and the rounded corners.
void drawPageOver(Painter& p, const Rect& page);
// Part of the page drawn again over something, faded from `a0` to `a1`
// (top to bottom, or left to right): dark water first, the page's glass
// only as it nears solid.
void drawPageVeil(Painter& p, const Rect& r, float a0, float a1, bool vertical);
// The dark scrim laid over artwork where text sits.
Color scrimColor();
// Frosted glass from the backdrop: blurred world, darkened, a tint and
// grain. `strength` 0..1 fades all of it.
void drawGlass(Painter& p, const Rect& r, float radius, float strength, Color tint);
// The lit rim of a glass shape: brighter along the top.
void drawRim(Painter& p, const Rect& r, float radius, float strength);
// A lighter glass platter on glass: a pale fill (`fill`, alpha at the top)
// and a lit rim.
void drawPlatter(Painter& p, const Rect& r, float radius, float fill, float rim);
// A well sunk into the glass: deep water, darker than the page, with a
// faint rim (text fields, the keyboard's tray).
void drawWell(Painter& p, const Rect& r, float radius, float rim = 0.35f);
// The pale glow round a lifted thing, `k` 0..1.
void drawGlow(Painter& p, const Rect& r, float radius, float k);

// ---------------------------------------------------------------- controls

enum class ControlKind {
  Primary,    // the main action (Play)
  Secondary,  // other actions, filter pills
  Quiet,      // bare until pointed at (transport, track buttons)
  Tab,        // a tab: bare until chosen or pointed at
  Chosen,     // the chosen one of a set
  Danger,     // quits: red glass (overlay mode's Quit)
};
// Draws the control's back and states into `r` and returns the color for
// the icon and label. `selected` marks a chosen tab.
Color drawControl(Painter& p, const Rect& r, float radius, const Look& k, ControlKind kind, bool selected,
                  bool enabled);

// A tile on the view menu: its back and states.
void drawTileBack(Painter& p, const Rect& r, float radius, const Look& k);
// The round well behind a tile's icon.
Color wellColor(bool on, float lift);

// A row's highlight under the ray or focus (lists, grouped rows).
void drawRowHighlight(Painter& p, const Rect& r, float radius, const Look& k);
// The surface behind a group of rows.
void drawGroupBack(Painter& p, const Rect& r, float radius);
// A switch whose right edge is centered at `rightCenter`; returns its
// width.
float drawSwitch(Painter& p, Vec2 rightCenter, bool on, float lift);

// ---------------------------------------------------------------- cards

// Under the artwork: its shadow and glow.
void drawCardUnder(Painter& p, const Rect& r, float radius, const Look& k);
// Over the artwork: its lit edge, press and focus.
void drawCardOver(Painter& p, const Rect& r, float radius, const Look& k);

}  // namespace mt::ui
