// Where the screen is placed from: the anchor. Three modes:
//
// - Follow: world-placed; in plane mode it glides back in front after the
//   vehicle turns (YawFollow).
// - Lock: world-placed until Recenter.
// - Pinned: the screen keeps its spot in your view and follows where you
//   look (yaw and pitch) and where you go, smoothly (PinFollow).
//
// Follow and Lock differ only in plane mode. Pinned works with or without
// it. The environment stays world-placed in every mode (room()).
#pragma once

#include <string>

#include "core/math.h"
#include "scene/tracking.h"

namespace mt {

enum class Placement { Follow, Lock, Pinned };

const char* placementName(Placement p);  // "follow", "lock", "pinned"
// Unknown names give Follow.
Placement placementFromName(const std::string& s);
// The quick bar's tile steps through Follow, Lock and Pinned. Outside
// plane mode Follow does nothing, so the tile steps between Lock and Pinned.
Placement nextPlacement(Placement current, bool plane);

// Pinned placement: the screen stays in front of your eyes, like a window
// pinned to your view, but moves smoothly instead of being stuck to the
// head, so small head motion does not shake it.
//
// The view is the head with its roll left out: position, yaw and pitch.
// Home is the anchor's whole pose as seen from the view when it was pinned
// or a grab let go, so the screen keeps its direction and distance wherever
// you look. A follower trails the view on a critically damped spring
// (kOmega): no overshoot, 98% of a step in under 0.6 s. The anchor is home
// as seen from the follower. A home off to one side can roll the anchor as
// you look up or down; ScreenGeometry keeps the screen itself level.
//
// - A soft dead zone filters jitter and breathing: while the anchor rests
//   it does not move until the view is kZone (or kPosZone) away. The spring
//   pulls only on the part of the error past the zone, so the pull grows
//   from nothing at the edge: no snap when it starts. Once moving, the zone
//   shrinks away (kZoneCollapse) so the follower ends at the view, not at
//   the zone's edge. While the error is under kRegrowShare of the zone, the
//   zone grows back (kZoneRegrow) and the spring's damping brings the
//   anchor to rest; the next small motion then stays inside the zone.
// - The lag is capped: past kSoftLag the angle the follower trails by is squeezed smoothly toward kMaxLag (kSoftLagPos, kMaxLagPos for
//   position), so a fast turn never leaves the screen behind.
// Pure: no clock, no tracking, so the tests drive it with fixed steps.
class PinFollow {
 public:
  // Tuning. The Frame shows about 110 degrees across; the default screen
  // is about 60 wide.
  static constexpr float kZone = radians(1.5f);       // the view this far off before the screen moves
  static constexpr float kPosZone = 0.02f;            // m, the same for position
  static constexpr float kZoneCollapse = 0.1f;        // s, the zone shrinks away once moving
  static constexpr float kZoneRegrow = 0.25f;         // s, and grows back once caught up
  static constexpr float kRegrowShare = 0.1f;         // caught up: under this share of the zone
  static constexpr float kOmega = 10.0f;              // rad/s; higher is quicker
  static constexpr float kSoftLag = radians(8);       // trailing up to this is the spring's own
  static constexpr float kMaxLag = radians(15);       // and never more than this
  static constexpr float kSoftLagPos = 0.15f;         // m
  static constexpr float kMaxLagPos = 0.3f;           // m
  static constexpr float kMaxPitch = radians(89);     // straight up or down stays defined
  // A move ends once the zone is back and the anchor is this slow; the
  // last step is too small to see.
  static constexpr float kSettleTurn = radians(0.2f);  // rad/s
  static constexpr float kSettleSpeed = 0.002f;        // m/s

  // Home is `anchor` as it sits from `head` now; any move stops.
  void pin(const Pose& head, const Pose& anchor);
  // Home straight ahead (no offset), and glide there now, even from inside
  // the zone.
  void recenter(const Pose& head);
  // One step. `anchor` is the pinned anchor; it changes while it moves.
  // While `held` (a grab) nothing moves; on release home is where the
  // screen was left. True while moving.
  bool update(const Pose& head, Pose& anchor, float dt, bool held);

  bool moving() const { return moving_; }
  // Times it started moving from rest.
  int moves() const { return moves_; }
  // How far the view is from the follower now (radians; m sideways and up).
  float yawOff() const { return yawOff_; }
  float pitchOff() const { return pitchOff_; }
  float posOff() const { return posOff_; }
  float heightOff() const { return heightOff_; }
  // Current speed of the follower's yaw (rad/s), for tests.
  float turnSpeed() const { return yawVel_; }

 private:
  // Home: the anchor as seen from the view. After a recenter it eases from
  // there to straight ahead: `homeShare_` of it is left.
  Pose home_;
  float homeShare_ = 1, homeVel_ = 0;
  bool homing_ = false;
  // The follower: yaw (unwrapped), pitch and position, with speeds.
  float yaw_ = 0, pitch_ = 0, yawVel_ = 0, pitchVel_ = 0;
  Vec3 pos_, vel_;
  float zone_ = 1;  // share of the dead zone in force, 0..1
  bool moving_ = false, held_ = false;
  int moves_ = 0;
  float yawOff_ = 0, pitchOff_ = 0, posOff_ = 0, heightOff_ = 0;
};

class ScreenAnchor {
 public:
  static constexpr float kGlide = 2.2f;  // s for a follow glide back in front

  // The first head pose seen: the anchor starts there.
  bool valid() const { return valid_; }
  void start(const Pose& head);

  // `followAllowed`: plane mode on, no grab under way.
  // `held`: a grab is under way (Pinned waits, then pins where the screen
  // was left). Returns true while the anchor moves.
  bool update(const Pose& head, float dt, bool followAllowed, bool held = false);

  // Changes the mode. Pinning keeps the screen where it is now and makes
  // that its spot in view. Leaving Pinned leaves the screen
  // world-placed where it is, in view; the anchor becomes level again
  // (it may have pitch while pinned), so the caller re-expresses the
  // placement in it.
  void setMode(Placement m, const Pose& head);
  Placement mode() const { return mode_; }
  bool pinned() const { return mode_ == Placement::Pinned; }
  // Brings the screen back in front. Pinned stays pinned and glides there
  // (home becomes straight ahead). `roomOnly` (the runtime recentered):
  // while pinned, only the room comes round.
  void recenter(const Pose& head, bool roomOnly = false);
  // Back to an earlier copy of itself (undoing a reset). The room eases
  // back rather than jumping; a world-placed anchor glides back to where
  // it was. A pinned one is back at once: the caller hides the step.
  void restore(const ScreenAnchor& earlier);

  // Screen placements are relative to this.
  const Pose& anchor() const { return anchor_; }
  // The world-placed anchor; the environment uses it.
  const Pose& room() const { return room_; }
  // The world anchor's target (for plane mode follow).
  const Pose& target() const { return target_; }
  int follows() const { return follows_; }
  const PinFollow& pinFollow() const { return pin_; }
  float offCenter() const { return follow_.offCenter(); }
  YawFollow& yawFollow() { return follow_; }

 private:
  Placement mode_ = Placement::Follow;
  bool valid_ = false;
  Pose anchor_, target_, room_;
  float tau_ = 0.12f;  // how fast a recenter catches up
  Pose glideFrom_;
  float glideT_ = -1;
  bool roomEase_ = false;  // the room catches up with the anchor after Pinned
  YawFollow follow_;
  PinFollow pin_;
  int follows_ = 0;
};

}  // namespace mt
