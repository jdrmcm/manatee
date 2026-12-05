// Overlay shapes (rays, cursors, corner handles) as flat cards for an XR
// compositor. Each card is a quad in the world that holds one shape, or one
// group of shapes in the same plane (the two arms of a corner handle). The
// XR front end draws each card into a cell of a small texture and submits it
// as a quad layer after every other layer, so the compositor shows it on top
// of the panels and the screen, at its true depth in both eyes.
#pragma once

#include <vector>

#include "scene/layers.h"

namespace mt {

struct OverlayCard {
  Pose pose;      // center; the card lies in the local XY plane, facing +Z
  Vec2 half;      // half extents, meters
  std::vector<const OverlayShape*> shapes;
  int cellW = 0, cellH = 0;  // texture cell size, pixels
};

// `eye`: the point rays turn to face (between the eyes).
std::vector<OverlayCard> overlayCards(const std::vector<OverlayShape>& shapes, Vec3 eye);

}  // namespace mt
