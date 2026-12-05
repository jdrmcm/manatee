// Colors, sizes and spacing shared by all UI. One place to tune the look.
#pragma once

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
  Color accent = Color::hex(0xF2B45AFF);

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

}  // namespace mt::ui
