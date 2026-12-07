// Device-neutral input. Front ends (OpenXR, desktop, scripts) fill an
// InputFrame each loop; the app never sees devices directly.
#pragma once

#include <string>
#include <vector>

#include "core/math.h"

namespace mt {

enum class PointerSource { Controller, Hand, Mouse };

struct PointerState {
  int id = 0;                 // stable per device: 0 left, 1 right, 2 mouse
  PointerSource source = PointerSource::Controller;
  bool active = false;        // tracked this frame
  Ray ray;                    // world space aim ray
  bool select = false;        // trigger, pinch, left mouse button
  bool grab = false;          // squeeze / grip; grabs the screen anywhere
  Vec2 stick;                 // thumbstick on the same hand, -1..1
  float push = 0;             // extra push (+) / pull (-) this frame, e.g. mouse wheel
  bool drawRay = true;        // false for the mouse (the ray starts at the eye)
  Vec3 right;                 // the controller's +X in world space, zero if unknown
};

// Peek: a short press of the peek button toggles passthrough on or off.
// RayTilt: turns the controller ray tilt on or off.
enum class NavKey { Up, Down, Left, Right, Accept, Back, Menu, Recenter, PlayPause, Peek, RayTilt };

struct InputFrame {
  double time = 0;  // seconds
  float dt = 0;
  Pose head;        // world space, as the runtime reports it
  // The runtime's location flags for the head. A desktop is always sure.
  bool headOrientationValid = true, headPositionValid = true;
  bool headOrientationTracked = true, headPositionTracked = true;
  std::vector<PointerState> pointers;
  std::vector<NavKey> keys;  // discrete presses this frame
  Vec2 navStick;             // analog navigation stick, turned into repeats by the app
  int navStickPointer = -1;  // the pointer whose stick that is, -1 if none (gamepad)
  bool peek = false;         // peek button held: show the real world while held
  bool userActive = false;   // any input at all, keeps controls awake
  std::string text;          // typed characters (UTF-8); '\b' erases one
};

}  // namespace mt
