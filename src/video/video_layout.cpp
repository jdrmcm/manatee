#include "video/video_layout.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace mt {

FrameRect eyeRect(const VideoLayout& l, int eye) {
  FrameRect r;
  if (!l.stereo()) return r;
  bool second = (eye != 0) != l.swapEyes;
  if (l.packing == StereoPacking::SideBySide) {
    r.w = 0.5f;
    r.x = second ? 0.5f : 0.f;
  } else {
    r.h = 0.5f;
    r.y = second ? 0.5f : 0.f;
  }
  return r;
}

PixelRect eyePixels(const VideoLayout& l, int eye, int w, int h) {
  if (!l.stereo() || w < 8 * kEyeInset || h < 8 * kEyeInset) return {0, 0, w, h};
  FrameRect f = eyeRect(l, eye);
  PixelRect r{0, 0, w, h};
  if (l.packing == StereoPacking::SideBySide) {
    r.w = w / 2;
    r.x = f.x > 0 ? w - r.w : 0;
    r.x += kEyeInset;
    r.w -= 2 * kEyeInset;
  } else {
    r.h = h / 2;
    r.y = f.y > 0 ? 0 : h - r.h;  // the top half is the upper rows
    r.y += kEyeInset;
    r.h -= 2 * kEyeInset;
  }
  return r;
}

float eyeAspect(const VideoLayout& l, float frameAspect) {
  if (l.projection == Projection::Sphere180) return 1.f;
  if (l.projection == Projection::Sphere360) return 2.f;
  if (!l.stereo()) return frameAspect;
  bool sbs = l.packing == StereoPacking::SideBySide;
  float a = l.squeezed ? frameAspect : sbs ? frameAspect * 0.5f : frameAspect * 2.f;
  // Some Matroska writers (ffmpeg's) give the size of one eye's picture as
  // the frame's, whether it is squeezed or not. That shows as a picture
  // half as wide or high as any film.
  if (sbs && a < 1.2f && std::fabs(a - 1) > 0.04f) a *= 2;
  if (!sbs && a > 2.9f) a *= 0.5f;
  return a;
}

std::string layoutId(const VideoLayout& l) {
  std::string id;
  const char* packing = l.packing == StereoPacking::SideBySide ? "sbs" : "tb";
  if (l.spherical()) {
    id = l.projection == Projection::Sphere180 ? "180" : "360";
    if (l.stereo()) id += std::string("-") + packing;
  } else {
    id = l.stereo() ? std::string(packing) + (l.squeezed ? "-half" : "-full") : "flat";
  }
  if (l.stereo() && l.swapEyes) id += "-swap";
  return id;
}

bool layoutFromId(const std::string& id, VideoLayout& out) {
  for (VideoLayout l : allLayouts())
    for (bool swap : {false, true}) {
      if (swap && !l.stereo()) continue;
      l.swapEyes = swap;
      if (layoutId(l) == id) {
        out = l;
        return true;
      }
    }
  return false;
}

std::string layoutTitle(const VideoLayout& l) {
  std::string packing = l.packing == StereoPacking::SideBySide ? "side by side" : "top and bottom";
  if (l.spherical())
    return std::string(l.projection == Projection::Sphere180 ? "180" : "360") + (l.stereo() ? ", " + packing : "");
  if (!l.stereo()) return "Flat";
  return "3D, " + packing + (l.squeezed ? ", half" : ", full");
}

const std::vector<VideoLayout>& allLayouts() {
  using P = Projection;
  using S = StereoPacking;
  static const std::vector<VideoLayout> all = {
      {P::Flat, S::Mono, false, false},
      {P::Flat, S::SideBySide, true, false},
      {P::Flat, S::SideBySide, false, false},
      {P::Flat, S::TopBottom, true, false},
      {P::Flat, S::TopBottom, false, false},
      {P::Sphere180, S::Mono, false, false},
      {P::Sphere180, S::SideBySide, false, false},
      {P::Sphere180, S::TopBottom, false, false},
      {P::Sphere360, S::Mono, false, false},
      {P::Sphere360, S::SideBySide, false, false},
      {P::Sphere360, S::TopBottom, false, false},
  };
  return all;
}

// ---------------------------------------------------------------- Names

namespace {

struct Token {
  std::string text;  // lower case
  bool capitals;     // written in capitals (or digits) only
  char before;       // the character before it, 0 at the start
};

std::vector<Token> split(const std::string& name) {
  std::vector<Token> out;
  size_t i = 0;
  auto alnum = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; };
  while (i < name.size()) {
    if (!alnum(name[i])) {
      ++i;
      continue;
    }
    Token t{"", true, i ? name[i - 1] : char(0)};
    for (; i < name.size() && alnum(name[i]); ++i) {
      if (std::islower(static_cast<unsigned char>(name[i]))) t.capitals = false;
      t.text += char(std::tolower(static_cast<unsigned char>(name[i])));
    }
    out.push_back(std::move(t));
  }
  return out;
}

bool isNumber(const std::string& s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
}

struct Mark {
  StereoPacking packing;
  std::optional<bool> squeezed;
  bool swapEyes;
  // Strong: nothing else is written like this. Film: only used for flat
  // 3D films, so it never makes a "180" beside it a sphere.
  bool strong, film;
};

bool markOf(const std::string& t, Mark& m) {
  using S = StereoPacking;
  static const struct {
    const char* text;
    Mark mark;
  } marks[] = {
      {"sbs", {S::SideBySide, {}, false, false, false}},     {"hsbs", {S::SideBySide, true, false, true, true}},
      {"halfsbs", {S::SideBySide, true, false, true, true}}, {"fsbs", {S::SideBySide, false, false, true, true}},
      {"fullsbs", {S::SideBySide, false, false, true, true}}, {"lr", {S::SideBySide, {}, false, false, false}},
      {"rl", {S::SideBySide, {}, true, false, false}},       {"3dh", {S::SideBySide, {}, false, true, false}},
      {"tb", {S::TopBottom, {}, false, false, false}},       {"bt", {S::TopBottom, {}, true, false, false}},
      {"ou", {S::TopBottom, {}, false, false, false}},       {"tab", {S::TopBottom, {}, false, false, false}},
      {"3dv", {S::TopBottom, {}, false, true, false}},       {"hou", {S::TopBottom, true, false, false, true}},
      {"htb", {S::TopBottom, true, false, false, true}},     {"htab", {S::TopBottom, true, false, true, true}},
      {"halfou", {S::TopBottom, true, false, true, true}},   {"halftb", {S::TopBottom, true, false, true, true}},
      {"fou", {S::TopBottom, false, false, false, true}},    {"ftab", {S::TopBottom, false, false, true, true}},
      {"fullou", {S::TopBottom, false, false, true, true}},
  };
  for (auto& e : marks)
    if (t == e.text) {
      m = e.mark;
      return true;
    }
  return false;
}

bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

// "vr", a word that ends in it ("studiovr", "gearvr"), or a headset's name.
// Not the recorders, "dvr" and "pvr".
bool speaksOfVr(const std::string& t) {
  if (startsWith(t, "oculus") || t == "vive" || t == "htcvive") return true;
  if (t.size() < 2 || t.compare(t.size() - 2, 2, "vr") != 0) return false;
  return t != "dvr" && t != "pvr" && t != "hddvr";
}

}  // namespace

LayoutHints layoutFromName(const std::string& full) {
  // The folder and a file ending are not part of the name.
  std::string name = full.substr(full.find_last_of('/') == std::string::npos ? 0 : full.find_last_of('/') + 1);
  if (size_t dot = name.find_last_of('.'); dot != std::string::npos && dot > 0) {
    static const char* const endings[] = {"mkv", "mp4", "m4v", "mov", "webm", "avi", "ts", "m2ts", "mpg", "mpeg", "wmv",
                                          "flv", "ogv"};
    std::string end = name.substr(dot + 1);
    for (char& c : end) c = char(std::tolower(static_cast<unsigned char>(c)));
    for (const char* e : endings)
      if (end == e) {
        name.resize(dot);
        break;
      }
  }
  LayoutHints out;
  std::vector<Token> t = split(name);
  const size_t n = t.size();
  bool has3d = false;
  for (auto& k : t) {
    // Lenses that are not equirectangular: not supported, so not guessed.
    if (startsWith(k.text, "fisheye") || startsWith(k.text, "mkx2") || startsWith(k.text, "vrca2") || k.text == "rf52")
      return {};
    has3d |= k.text == "3d";
    out.vr |= speaksOfVr(k.text);
  }
  auto use = [&](const Mark& m) {
    if (out.packing) return;
    out.packing = m.packing;
    out.squeezed = m.squeezed;
    out.swapEyes = m.swapEyes;
  };
  // The token beside `i`, past a "3d", or null.
  auto beside = [&](size_t i, int step) -> const Token* {
    for (long j = long(i) + step; j >= 0 && j < long(n); j += step)
      if (t[size_t(j)].text != "3d") return &t[size_t(j)];
    return nullptr;
  };

  // The projection, and the packing written beside it.
  for (size_t i = 0; i < n && !out.projection; ++i) {
    const std::string& s = t[i].text;
    if (s == "vr180" || s == "180vr" || s == "180x180") out.projection = Projection::Sphere180;
    if (s == "vr360" || s == "360vr" || startsWith(s, "equirect")) out.projection = Projection::Sphere360;
    bool is180 = startsWith(s, "180"), is360 = startsWith(s, "360");
    if (out.projection || (!is180 && !is360)) continue;
    Projection p = is180 ? Projection::Sphere180 : Projection::Sphere360;
    Mark m;
    if (s.size() > 3) {  // "180lr", "360tb"
      if (markOf(s.substr(3), m) && !m.film) {
        out.projection = p;
        use(m);
      }
      continue;
    }
    for (int step : {1, -1}) {
      const Token* o = beside(i, step);
      if (!o) continue;
      if (o->text == "vr") out.projection = p;
      if (o->text == "mono") {
        out.projection = p;
        out.packing = StereoPacking::Mono;
      } else if (markOf(o->text, m) && !m.film) {
        out.projection = p;
        use(m);
      }
      if (out.projection) break;
    }
  }
  // "equirectangular 180".
  if (out.projection == Projection::Sphere360)
    for (size_t i = 0; i < n; ++i)
      if (startsWith(t[i].text, "equirect"))
        for (int step : {1, -1})
          if (const Token* o = beside(i, step); o && o->text == "180") out.projection = Projection::Sphere180;

  // The packing anywhere in the name.
  for (size_t i = 0; i < n && !out.packing; ++i) {
    Mark m;
    if (!markOf(t[i].text, m)) continue;
    const std::string& s = t[i].text;
    const std::string prev = i ? t[i - 1].text : "", next = i + 1 < n ? t[i + 1].text : "";
    if (!m.squeezed) {
      if (prev == "half" || prev == "h" || next == "half") m.squeezed = true;
      if (prev == "full" || prev == "f") m.squeezed = false;
    }
    bool ok = m.strong || m.squeezed.has_value();
    if (s == "hou" || s == "htb" || s == "fou") ok = has3d;  // Houston, Hack the Box
    if (!ok && s == "sbs") {
      // Also a broadcaster, which comes first or before the kind of copy.
      ok = has3d || out.projection || (i > 0 && !startsWith(next, "web") && next != "hdtv");
    } else if (!ok) {
      // Two letters that are often words or units ("2 TB", "ou"): written
      // as a mark, and with "3D" in the name or at its end.
      bool written = t[i].capitals || (t[i].before != ' ' && t[i].before != 0);
      bool end = i + 1 == n && i > 0 && t[i].before != ' ';
      bool near3d = prev == "3d" || next == "3d";
      bool pair = s == "lr" || s == "rl" || s == "bt";
      ok = written && !isNumber(prev) && (end || near3d || (has3d && !pair) || out.projection);
    }
    if (ok) use(m);
  }
  return out;
}

LayoutHints layoutFromStereoMode(const std::string& mode) {
  LayoutHints h;
  if (mode == "sbs2l" || mode == "sbs2r") h.packing = StereoPacking::SideBySide;
  if (mode == "ab2l" || mode == "ab2r") h.packing = StereoPacking::TopBottom;
  h.swapEyes = h.packing && mode.back() == 'r';
  return h;
}

namespace {

// One eye's map is 1:1 for 180 degrees and 2:1 for 360, so a frame twice
// as wide or high holds two.
StereoPacking packingByShape(Projection p, float a) {
  float one = p == Projection::Sphere180 ? 1.f : 2.f;
  if (a > one * 1.5f) return StereoPacking::SideBySide;
  if (a > 0 && a < one / 1.5f) return StereoPacking::TopBottom;
  return StereoPacking::Mono;
}

// Flat 3D: two whole pictures make a frame far from a film's shape.
bool squeezedByShape(StereoPacking s, float a) {
  return a <= 0 || (s == StereoPacking::SideBySide ? a < 2.6f : a > 1.25f);
}

}  // namespace

VideoLayout withProjection(const VideoLayout& now, Projection p, const VideoLayout& found, float a) {
  if (p == now.projection) return now;
  if (p == found.projection) return found;
  VideoLayout l;
  l.projection = p;
  if (p == Projection::Flat) return l;
  l.packing = a > 0 ? packingByShape(p, a) : now.packing;
  // The shape does not show two eyes, but the viewer said 3D.
  if (!l.stereo() && !now.spherical() && p == Projection::Sphere180) l.packing = now.packing;
  l.swapEyes = l.packing == now.packing && l.stereo() && now.swapEyes;
  return l;
}

VideoLayout withPacking(const VideoLayout& now, StereoPacking s, float a) {
  if (s == now.packing) return now;
  VideoLayout l;
  l.projection = now.projection;
  l.packing = s;
  l.squeezed = !l.spherical() && l.stereo() && squeezedByShape(s, a);
  return l;
}

ResolvedLayout resolveLayout(const std::string& choice, const std::string& stereoMode, const std::string& name,
                             float a) {
  ResolvedLayout r;
  if (!choice.empty() && layoutFromId(choice, r.layout)) {
    r.source = LayoutSource::Choice;
    return r;
  }
  LayoutHints file = layoutFromStereoMode(stereoMode), named = layoutFromName(name);
  if (named.vr && !named.projection && a > 0) {
    auto near = [a](float shape) { return std::fabs(a / shape - 1) < 0.03f; };
    if (near(2.f) || near(0.5f)) named.projection = Projection::Sphere180;
    if (near(1.f)) named.projection = Projection::Sphere360;
  }
  if (!file.any() && !named.any()) return r;
  r.source = file.any() ? LayoutSource::File : LayoutSource::Name;
  VideoLayout& l = r.layout;
  l.projection = named.projection.value_or(Projection::Flat);
  const LayoutHints& packed = file.packing ? file : named;
  if (packed.packing) {
    l.packing = *packed.packing;
    l.swapEyes = l.stereo() && packed.swapEyes;
  } else {
    l.packing = packingByShape(l.projection, a);  // a sphere and nothing about the eyes
  }
  if (!l.spherical() && l.stereo()) {
    bool same = named.packing == l.packing;
    l.squeezed = same && named.squeezed ? *named.squeezed : squeezedByShape(l.packing, a);
  }
  return r;
}

}  // namespace mt
