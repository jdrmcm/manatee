#include "scene/overlay_cards.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace mt {

std::vector<OverlayCard> overlayCards(const std::vector<OverlayShape>& input, Vec3 eye) {
  std::vector<OverlayCard> out;
  std::map<int, size_t> groups;
  // Rays and cursors first: when the runtime's layer limit cuts the list,
  // the handles go before them.
  std::vector<const OverlayShape*> shapes;
  for (const OverlayShape& s : input)
    if (s.kind == OverlayShape::Kind::Ray || s.kind == OverlayShape::Kind::Disc) shapes.push_back(&s);
  for (const OverlayShape& s : input)
    if (s.kind != OverlayShape::Kind::Ray && s.kind != OverlayShape::Kind::Disc) shapes.push_back(&s);
  for (const OverlayShape* sp : shapes) {
    const OverlayShape& s = *sp;
    if (s.kind == OverlayShape::Kind::Ray) {
      Vec3 axis = s.b - s.a;
      float len = length(axis);
      if (len < 1e-4f) continue;
      Vec3 mid = (s.a + s.b) * 0.5f;
      // Turned about its own axis to face the eye, as the renderer draws it:
      // toward the eye from the closest point on the segment, which stays
      // steady when the eye comes near the beam. With the eye on the axis
      // any turn shows it end on; take a fixed side then.
      Vec3 closest = s.a + axis * clampf(dot(eye - s.a, axis) / (len * len), 0, 1);
      Vec3 side = cross(axis, eye - closest);
      if (length(side) < 1e-6f * len) side = cross(axis, std::fabs(axis.y) < 0.9f * len ? Vec3{0, 1, 0} : Vec3{1, 0, 0});
      if (length(side) < 1e-9f) continue;
      Vec3 z = normalize(cross(normalize(side), axis * (1.0f / len)));
      OverlayCard c;
      c.pose = {mid, lookRotation(-z, axis)};
      c.half = {s.width * 0.5f, len * 0.5f};
      c.shapes.push_back(&s);
      c.cellW = 32;
      c.cellH = 256;
      out.push_back(std::move(c));
      continue;
    }
    if (s.kind == OverlayShape::Kind::Arc) {
      // The bend of a corner bracket lies inside the card of its arms.
      if (auto it = s.group >= 0 ? groups.find(s.group) : groups.end(); it != groups.end()) {
        out[it->second].shapes.push_back(&s);
        continue;
      }
      // Only the part of the circle the arc covers (it lies about local +X),
      // not the whole circle round the screen's corner: a card that size
      // would sit over a quarter of the picture.
      float pad = s.width * 1.5f;
      float x0 = s.radius * std::cos(s.aperture) - pad, x1 = s.radius + pad;
      float y1 = s.radius * std::sin(s.aperture) + pad;
      OverlayCard c;
      c.pose = {s.pose.transform({(x0 + x1) * 0.5f, 0, 0}), s.pose.orientation};
      c.half = {(x1 - x0) * 0.5f, y1};
      c.shapes.push_back(&s);
      out.push_back(std::move(c));
      continue;
    }
    // Rounded rects and discs: the renderer grows the quad by 15% for
    // antialiasing; the card does the same.
    Vec2 hs{s.size.x * 0.5f, s.size.y * 0.5f};
    float g = std::max(hs.x, hs.y) * 0.15f;
    Vec2 e{hs.x + g, hs.y + g};
    if (s.group >= 0) {
      auto it = groups.find(s.group);
      if (it != groups.end()) {
        // Grow the group's card (in its own plane) to take this shape too.
        OverlayCard& c = out[it->second];
        Vec3 lc = c.pose.inverseTransform(s.pose.position);
        float lox = std::min(-c.half.x, lc.x - e.x), hix = std::max(c.half.x, lc.x + e.x);
        float loy = std::min(-c.half.y, lc.y - e.y), hiy = std::max(c.half.y, lc.y + e.y);
        c.pose.position = c.pose.transform({(lox + hix) * 0.5f, (loy + hiy) * 0.5f, 0});
        c.half = {(hix - lox) * 0.5f, (hiy - loy) * 0.5f};
        c.shapes.push_back(&s);
        continue;
      }
      groups[s.group] = out.size();
    }
    OverlayCard c;
    c.pose = s.pose;
    c.half = e;
    c.shapes.push_back(&s);
    out.push_back(std::move(c));
  }
  // Cell sizes: about the card's aspect, 128 px on the long side.
  for (OverlayCard& c : out) {
    if (c.cellW) continue;
    float a = c.half.x / std::max(c.half.y, 1e-6f);
    // A thin arc needs more pixels across its circle to stay smooth.
    int cell = !c.shapes.empty() && c.shapes[0]->kind == OverlayShape::Kind::Arc ? 192 : 128;
    c.cellW = a >= 1 ? cell : std::max(16, int(std::lround(cell * a)));
    c.cellH = a >= 1 ? std::max(16, int(std::lround(cell / a))) : cell;
  }
  return out;
}

}  // namespace mt
