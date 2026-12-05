// Line breaking and ellipsis on shaped text. The text is shaped once;
// lines break at spaces (or anywhere, for a word longer than a line).
#pragma once

#include <string>
#include <vector>

#include "gfx/font.h"

namespace mt::ui {

struct TextLayout {
  std::vector<ShapedText> lines;  // glyph x relative to each line start
  float width = 0;                // widest line
  bool truncated = false;
};

// `maxWidth` <= 0 means one unbroken line. `maxLines` 0 means no limit; the
// last allowed line ends in an ellipsis when text is left over.
TextLayout layoutText(FontSystem& fonts, const std::string& text, int px, FontWeight weight, float maxWidth,
                      int maxLines);

}  // namespace mt::ui
