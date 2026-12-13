// Where a panel that rides with the screen goes (the YouTube comments while
// a video plays): beside the screen's right edge, at its distance, turned
// toward the viewer and about as tall as the screen. When the screen is so
// wide or near that the panel would sit far off to the side, it goes over
// the right part of the screen instead.
#pragma once

#include "core/math.h"
#include "scene/screen.h"

namespace mt {

struct SidePanelFit {
  Pose pose;                // world, center of the panel quad, facing +Z
  float width = 0, height = 0;  // meters
  float metersPerPx = 0;
  bool over = false;        // over the right part of the screen
  float besideAngle = 0;    // degrees from the screen's center to where the panel would sit beside it
};

// Beside the screen while the panel's center stays within this angle of
// the screen's center as seen from the viewer, shrinking down to the
// least scale to stay inside it; past it even at that size, over the
// screen. Back beside under the lower angle, so it does not flip at the
// edge.
constexpr float kSideBesideLimit = 45.0f, kSideBesideReturn = 41.0f;
// Over the screen, its center no further than this from the screen's center.
constexpr float kSideOverMaxAngle = 32.0f;
// Beside, the panel scales to the screen's height within these limits of
// the standard UI density (readable, never huge).
constexpr float kSideMinScale = 0.8f, kSideMaxScale = 1.5f;
constexpr float kSideGapPx = 28;      // between the screen's edge and the panel
constexpr float kSideOverMarginPx = 36;  // from the screen's edges, over it

// `g` is the screen, `viewer` the eye point it faces (world), `px` the
// panel's size in pixels and `mpp` meters per pixel at the standard
// density for the screen's distance. `wasOver` is the last answer.
// `overBottom` is the lowest the panel may reach over the screen, in
// screen-local meters (the top of the player controls).
SidePanelFit fitSidePanel(const ScreenGeometry& g, Vec3 viewer, Vec2 px, float mpp, bool wasOver, float overBottom);

// The outer edge of a box hung under a lower corner of the screen, meters
// from the screen's middle along its width: flush with the screen's edge,
// or further out to keep `clearHalf` (half of what sits in the middle,
// with the gap) free. The dock (left) and Quit (right) both use it, so
// they mirror each other.
float underCornerEdge(float screenWidth, float boxWidth, float clearHalf);

}  // namespace mt
