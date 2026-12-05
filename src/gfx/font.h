// Text: FreeType rasterizes, HarfBuzz shapes, glyphs go into one R8 atlas.
// Glyphs render at the exact pixel size asked for, with 4 horizontal
// sub-pixel positions, so text stays sharp at any size.
//
// Characters Noto Sans lacks (Japanese, Chinese, Korean) come from a
// fallback: Noto Sans CJK from the system when installed, else the bundled
// subset (one weight, made bolder for Medium and SemiBold).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "gfx/shader.h"

typedef struct FT_LibraryRec_* FT_Library;
typedef struct FT_FaceRec_* FT_Face;
struct hb_font_t;
struct hb_buffer_t;

namespace mt {

enum class FontWeight { Regular = 0, Medium = 1, SemiBold = 2 };

struct ShapedGlyph {
  uint32_t glyph;
  float x, y;  // pen position relative to the run origin (baseline), pixels
  uint32_t cluster = 0;  // byte offset of the source text it came from
  float advance = 0;
  uint8_t face = 0;  // 0: the main face, 1..: fallbacks
};

struct ShapedText {
  std::vector<ShapedGlyph> glyphs;
  float width = 0;
  float ascender = 0, descender = 0;  // pixels, descender is negative
  FontWeight weight = FontWeight::Regular;
  int px = 0;
};

struct AtlasGlyph {
  float u0, v0, u1, v1;
  int w, h;          // bitmap size
  int left, top;     // bearing from pen position
};

class FontSystem {
 public:
  FontSystem();
  ~FontSystem();
  FontSystem(const FontSystem&) = delete;
  FontSystem& operator=(const FontSystem&) = delete;

  bool init();  // loads the bundled faces; GL texture is created lazily
  ShapedText shape(const std::string& utf8, int px, FontWeight weight);
  // Rasterizes on demand. `subpixel` is 0..3 (quarter pixels).
  const AtlasGlyph* glyph(FontWeight weight, int px, uint32_t glyphId, int subpixel, int face = 0);
  GLuint atlasTexture() const { return atlas_.id; }
  // True when glyphs were added since the last call; the caller re-uploads.
  void uploadIfDirty();

 private:
  struct Face {
    FT_Face face = nullptr;
    hb_font_t* hb = nullptr;
    int currentPx = 0;
    float embolden = 0;  // extra stroke, as a fraction of the pixel size
  };
  void setSize(Face& f, int px);
  bool openFace(Face& f, const std::string& path, int index, float embolden);
  Face& faceAt(FontWeight w, int face);
  void shapeRun(ShapedText& out, const std::string& utf8, size_t start, size_t len, int face, float& x);

  FT_Library lib_ = nullptr;
  Face faces_[3];
  std::vector<Face> fallbacks_[3];
  hb_buffer_t* buf_ = nullptr;

  static constexpr int kAtlas = 4096;
  std::vector<uint8_t> pixels_;
  Texture atlas_;
  bool dirty_ = false;
  int dirtyMinY_ = kAtlas, dirtyMaxY_ = 0;
  int shelfX_ = 1, shelfY_ = 1, shelfH_ = 0;
  std::unordered_map<uint64_t, AtlasGlyph> cache_;
};

}  // namespace mt
