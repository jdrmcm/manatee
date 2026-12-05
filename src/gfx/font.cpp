#include "gfx/font.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <hb-ft.h>
#include <hb.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>

#include "core/log.h"
#include "core/paths.h"

namespace mt {

FontSystem::FontSystem() = default;

FontSystem::~FontSystem() {
  auto done = [](Face& f) {
    if (f.hb) hb_font_destroy(f.hb);
    if (f.face) FT_Done_Face(f.face);
  };
  for (auto& f : faces_) done(f);
  for (auto& list : fallbacks_)
    for (auto& f : list) done(f);
  if (buf_) hb_buffer_destroy(buf_);
  if (lib_) FT_Done_FreeType(lib_);
  atlas_.destroy();
}

bool FontSystem::init() {
  if (FT_Init_FreeType(&lib_)) return false;
  const char* files[3] = {"fonts/NotoSans-Regular.ttf", "fonts/NotoSans-Medium.ttf",
                          "fonts/NotoSans-SemiBold.ttf"};
  for (int i = 0; i < 3; ++i) {
    std::string path = assetPath(files[i]);
    if (FT_New_Face(lib_, path.c_str(), 0, &faces_[i].face)) {
      LOGE("cannot load font %s", path.c_str());
      return false;
    }
    setSize(faces_[i], 16);
    faces_[i].hb = hb_ft_font_create_referenced(faces_[i].face);
    hb_ft_font_set_load_flags(faces_[i].hb, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT);
  }
  // CJK fallback, per weight: the system's full Noto Sans CJK if present,
  // else the bundled subset.
  const char* dirs[] = {"/usr/share/fonts/noto-cjk/", "/usr/share/fonts/opentype/noto/",
                        "/usr/share/fonts/google-noto-cjk/", "/usr/share/fonts/noto-cjk-fonts/"};
  const char* systemFiles[3] = {"NotoSansCJK-Regular.ttc", "NotoSansCJK-Medium.ttc", "NotoSansCJK-Bold.ttc"};
  const float bolder[3] = {0, 0.025f, 0.05f};
  std::string bundled = assetPath("fonts/NotoSansCJKjp-Subset.otf");
  const char* used = "none";
  // MATINEE_NO_SYSTEM_FONTS=1 tests the bundled subset, as on a headset
  // without the system font.
  const char* noSys = std::getenv("MATINEE_NO_SYSTEM_FONTS");
  bool system = !(noSys && *noSys && std::strcmp(noSys, "0") != 0);
  for (int w = 0; w < 3; ++w) {
    Face f;
    bool ok = false;
    for (const char* d : dirs) {
      if (!system) break;
      std::string path = std::string(d) + systemFiles[w];
      std::error_code ec;
      if (std::filesystem::exists(path, ec) && openFace(f, path, 0, 0)) {
        ok = true;
        used = "system";
        break;
      }
    }
    if (!ok && openFace(f, bundled, 0, bolder[w])) {
      ok = true;
      if (std::strcmp(used, "system") != 0) used = "bundled";
    }
    if (ok) fallbacks_[w].push_back(f);
  }
  LOGI("CJK fallback font: %s", used);
  buf_ = hb_buffer_create();
  pixels_.assign(size_t(kAtlas) * kAtlas, 0);
  return true;
}

bool FontSystem::openFace(Face& f, const std::string& path, int index, float embolden) {
  if (FT_New_Face(lib_, path.c_str(), index, &f.face)) {
    f.face = nullptr;
    return false;
  }
  f.embolden = embolden;
  setSize(f, 16);
  f.hb = hb_ft_font_create_referenced(f.face);
  hb_ft_font_set_load_flags(f.hb, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT);
  return true;
}

FontSystem::Face& FontSystem::faceAt(FontWeight w, int face) {
  auto& list = fallbacks_[int(w)];
  if (face <= 0 || face > int(list.size())) return faces_[int(w)];
  return list[size_t(face - 1)];
}

void FontSystem::shapeRun(ShapedText& out, const std::string& utf8, size_t start, size_t len, int face, float& x) {
  Face& f = faceAt(out.weight, face);
  setSize(f, out.px);
  hb_buffer_reset(buf_);
  // The whole text as context, so clusters stay byte offsets into it.
  hb_buffer_add_utf8(buf_, utf8.c_str(), int(utf8.size()), unsigned(start), int(len));
  hb_buffer_guess_segment_properties(buf_);
  // Tabular figures keep running times from jittering.
  hb_feature_t tnum;
  hb_feature_from_string("tnum", -1, &tnum);
  hb_shape(f.hb, buf_, &tnum, 1);
  unsigned n = 0;
  hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf_, &n);
  hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf_, &n);
  for (unsigned i = 0; i < n; ++i) {
    out.glyphs.push_back({info[i].codepoint, x + pos[i].x_offset / 64.0f, -pos[i].y_offset / 64.0f, info[i].cluster,
                          pos[i].x_advance / 64.0f, uint8_t(face)});
    x += pos[i].x_advance / 64.0f;
  }
}

void FontSystem::setSize(Face& f, int px) {
  if (f.currentPx == px) return;
  FT_Set_Pixel_Sizes(f.face, 0, px);
  f.currentPx = px;
  if (f.hb) hb_ft_font_changed(f.hb);
}

ShapedText FontSystem::shape(const std::string& utf8, int px, FontWeight weight) {
  ShapedText out;
  out.weight = weight;
  out.px = px;
  Face& f = faces_[int(weight)];
  setSize(f, px);
  out.ascender = f.face->size->metrics.ascender / 64.0f;
  out.descender = f.face->size->metrics.descender / 64.0f;
  out.glyphs.reserve(utf8.size());

  // Runs by face: a character goes to the first face that has it. Spaces
  // and marks the main face has stay in a fallback run around them.
  auto& fb = fallbacks_[int(weight)];
  float x = 0;
  size_t runStart = 0;
  int runFace = 0;
  for (size_t i = 0; i < utf8.size();) {
    unsigned char c = static_cast<unsigned char>(utf8[i]);
    size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    if (i + len > utf8.size()) len = 1;
    uint32_t cp = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
    for (size_t k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
    int face = 0;
    if (!fb.empty() && cp >= 0x2E80 && !FT_Get_Char_Index(f.face, cp)) {
      for (size_t k = 0; k < fb.size(); ++k)
        if (FT_Get_Char_Index(fb[k].face, cp)) {
          face = int(k) + 1;
          break;
        }
    } else if (runFace != 0 && (cp == ' ' || (cp >= 0x2000 && cp < 0x2070)) &&
               FT_Get_Char_Index(faceAt(weight, runFace).face, cp)) {
      face = runFace;
    }
    if (face != runFace && i > runStart) {
      shapeRun(out, utf8, runStart, i - runStart, runFace, x);
      runStart = i;
    }
    runFace = face;
    i += len;
  }
  if (utf8.size() > runStart) shapeRun(out, utf8, runStart, utf8.size() - runStart, runFace, x);
  out.width = x;
  return out;
}

const AtlasGlyph* FontSystem::glyph(FontWeight weight, int px, uint32_t glyphId, int subpixel, int face) {
  uint64_t key = (uint64_t(weight) << 60) | (uint64_t(px & 0xfff) << 44) |
                 (uint64_t(subpixel & 3) << 40) | (uint64_t(face & 0xf) << 36) | glyphId;
  auto it = cache_.find(key);
  if (it != cache_.end()) return &it->second;

  Face& f = faceAt(weight, face);
  setSize(f, px);
  FT_Vector delta{subpixel * 16, 0};  // quarter pixel in 26.6
  FT_Set_Transform(f.face, nullptr, &delta);
  AtlasGlyph g{};
  bool loaded = FT_Load_Glyph(f.face, glyphId, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0;
  if (loaded && f.embolden > 0 && f.face->glyph->format == FT_GLYPH_FORMAT_OUTLINE)
    FT_Outline_Embolden(&f.face->glyph->outline, FT_Pos(px * f.embolden * 64));
  if (loaded && FT_Render_Glyph(f.face->glyph, FT_RENDER_MODE_LIGHT) == 0) {
    FT_Bitmap& bm = f.face->glyph->bitmap;
    g.w = int(bm.width);
    g.h = int(bm.rows);
    g.left = f.face->glyph->bitmap_left;
    g.top = f.face->glyph->bitmap_top;
    if (g.w > 0 && g.h > 0) {
      if (shelfX_ + g.w + 1 > kAtlas) {
        shelfX_ = 1;
        shelfY_ += shelfH_ + 1;
        shelfH_ = 0;
      }
      if (shelfY_ + g.h + 1 > kAtlas) {
        // Atlas full: start over. Rare, since sizes are few.
        LOGW("glyph atlas full, clearing");
        cache_.clear();
        std::fill(pixels_.begin(), pixels_.end(), 0);
        shelfX_ = shelfY_ = 1;
        shelfH_ = 0;
        dirty_ = true;
        dirtyMinY_ = 0;
        dirtyMaxY_ = kAtlas;
      }
      for (int y = 0; y < g.h; ++y)
        std::memcpy(&pixels_[size_t(shelfY_ + y) * kAtlas + shelfX_], bm.buffer + y * bm.pitch, g.w);
      g.u0 = float(shelfX_) / kAtlas;
      g.v0 = float(shelfY_) / kAtlas;
      g.u1 = float(shelfX_ + g.w) / kAtlas;
      g.v1 = float(shelfY_ + g.h) / kAtlas;
      dirty_ = true;
      dirtyMinY_ = std::min(dirtyMinY_, shelfY_);
      dirtyMaxY_ = std::max(dirtyMaxY_, shelfY_ + g.h);
      shelfX_ += g.w + 1;
      shelfH_ = std::max(shelfH_, g.h);
    }
  }
  FT_Set_Transform(f.face, nullptr, nullptr);
  return &cache_.emplace(key, g).first->second;
}

void FontSystem::uploadIfDirty() {
  if (!atlas_.id) {
    atlas_.create(kAtlas, kAtlas, GL_R8);
    dirty_ = true;
    dirtyMinY_ = 0;
    dirtyMaxY_ = kAtlas;
  }
  if (!dirty_) return;
  glBindTexture(GL_TEXTURE_2D, atlas_.id);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, dirtyMinY_, kAtlas, dirtyMaxY_ - dirtyMinY_, GL_RED,
                  GL_UNSIGNED_BYTE, &pixels_[size_t(dirtyMinY_) * kAtlas]);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  dirty_ = false;
  dirtyMinY_ = kAtlas;
  dirtyMaxY_ = 0;
}

}  // namespace mt
