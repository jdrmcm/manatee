#include "ui/text.h"

#include <algorithm>

namespace mt::ui {

namespace {

ShapedText slice(const ShapedText& full, size_t from, size_t to) {
  ShapedText s;
  s.weight = full.weight;
  s.px = full.px;
  s.ascender = full.ascender;
  s.descender = full.descender;
  if (from >= to) return s;
  float x0 = full.glyphs[from].x;
  for (size_t i = from; i < to; ++i) {
    ShapedGlyph g = full.glyphs[i];
    g.x -= x0;
    s.glyphs.push_back(g);
  }
  const ShapedGlyph& last = full.glyphs[to - 1];
  s.width = last.x - x0 + last.advance;
  return s;
}

bool isSpace(char c) { return c == ' ' || c == '\t'; }

// Japanese and Chinese run without spaces: a line may break after any of
// their characters (U+3000 to U+9FFF, full-width forms).
bool breaksAfter(const std::string& text, uint32_t at) {
  if (at + 2 >= text.size()) return false;
  unsigned char c = static_cast<unsigned char>(text[at]);
  return (c >= 0xE3 && c <= 0xE9) || c == 0xEF;
}

}  // namespace

TextLayout layoutText(FontSystem& fonts, const std::string& text, int px, FontWeight weight, float maxWidth,
                      int maxLines) {
  TextLayout out;
  ShapedText full = fonts.shape(text, px, weight);
  size_t n = full.glyphs.size();
  if (maxWidth <= 0 || (full.width <= maxWidth && text.find('\n') == std::string::npos)) {
    out.width = full.width;
    out.lines.push_back(std::move(full));
    return out;
  }
  auto charAt = [&](size_t gi) -> char {
    uint32_t c = full.glyphs[gi].cluster;
    return c < text.size() ? text[c] : 0;
  };
  ShapedText ellipsis = fonts.shape("\xE2\x80\xA6", px, weight);

  size_t start = 0;
  while (start < n) {
    // Skip leading spaces on a new line.
    while (start < n && isSpace(charAt(start))) ++start;
    if (start >= n) break;
    bool lastAllowed = maxLines > 0 && int(out.lines.size()) == maxLines - 1;
    float x0 = full.glyphs[start].x;
    size_t breakAt = 0;  // index of the space we may break at (0: none yet)
    size_t end = start;
    bool forced = false;
    for (; end < n; ++end) {
      char c = charAt(end);
      if (c == '\n') {
        forced = true;
        break;
      }
      float right = full.glyphs[end].x - x0 + full.glyphs[end].advance;
      if (right > maxWidth && end > start) break;
      if (isSpace(c)) breakAt = end;
      else if (breaksAfter(text, full.glyphs[end].cluster) && end + 1 < n) breakAt = end + 1;
    }
    if (end >= n || forced) {
      // Rest fits (or a newline ends the line).
      if (lastAllowed && !forced) {
        out.lines.push_back(slice(full, start, end));
        start = n;
        break;
      }
      out.lines.push_back(slice(full, start, end));
      start = forced ? end + 1 : n;
      if (lastAllowed && start < n) {
        out.truncated = true;
        break;
      }
      continue;
    }
    if (lastAllowed) {
      // Cut this line to fit with an ellipsis.
      size_t cut = end;
      while (cut > start &&
             full.glyphs[cut - 1].x - x0 + full.glyphs[cut - 1].advance + ellipsis.width > maxWidth)
        --cut;
      while (cut > start && isSpace(charAt(cut - 1))) --cut;
      ShapedText line = slice(full, start, cut);
      for (auto g : ellipsis.glyphs) {
        g.x += line.width;
        line.glyphs.push_back(g);
      }
      line.width += ellipsis.width;
      out.lines.push_back(std::move(line));
      out.truncated = true;
      start = n;
      break;
    }
    size_t lineEnd = breakAt > start ? breakAt : end;
    out.lines.push_back(slice(full, start, lineEnd));
    start = lineEnd;
  }
  for (auto& l : out.lines) out.width = std::max(out.width, l.width);
  return out;
}

}  // namespace mt::ui
