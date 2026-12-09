// Where the screen is placed from: the anchor. Three modes:
//
// - Follow: world-placed; in plane mode it glides back in front after the
//   vehicle turns (YawFollow).
// - Lock: world-placed until Recenter.
// - Pinned: the screen keeps its spot in front of you, lazily: it stays
//   put while the head looks around it and glides after you once you have
//   turned or moved away and settled (PinFollow).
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

// Pinned placement: the screen calmly comes after you, without being
// stuck to your head. It works on the anchor alone, which stays level (a
// position and a yaw), so the screen never takes on the head's tilt.
//
// Home is where the anchor sat relative to the head (its yaw and its
// offset in the head's level frame) when it was pinned or a grab let go.
// While the head stays within kZone of home, nothing moves: you can look
// around the screen, read its edge or glance at a neighbour. Once the head
// has rested (turning slower than kRestTurn, moving slower than kRestMove)
// outside the zone for kDwell seconds, the target becomes home as seen
// from the head right then, and the anchor moves there on two critically
// damped springs in a row (kOmega): the motion starts and stops smoothly,
// never overshoots and covers 98% of the way in about 1.2 s. It never
// follows the head while the head moves. During a move, a head that comes
// to rest more than kRetargetZone from the target sets a new target; the
// springs keep their speed, so the motion bends toward it without a jolt.
// Pure: no clock, no tracking, so the tests drive it with fixed steps.
class PinFollow {
 public:
  // Tuning. The Frame shows about 110 degrees across.
  static constexpr float kZone = radians(25);          // head yaw off home before anything moves
  static constexpr float kPosZone = 0.35f;             // m off home sideways (walking, leaning)
  static constexpr float kHeightZone = 0.25f;          // m off home up or down (sitting up, standing)
  static constexpr float kRetargetZone = radians(8);   // during a move: off the target before it changes
  static constexpr float kRestTurn = radians(20);      // the head turns slower than this: resting
  static constexpr float kRestMove = 0.25f;            // m/s: moves slower than this: resting
  static constexpr float kDwell = 0.5f;                // s resting outside the zone before a move
  static constexpr float kOmega = 7.5f;                // rad/s, both springs; higher is quicker
  // A move ends this close to its target and this slow; the last step is
  // too small to see.
  static constexpr float kSettleAngle = radians(0.005f);
  static constexpr float kSettlePos = 0.0005f;        // m
  static constexpr float kSettleTurn = radians(0.1f);  // rad/s
  static constexpr float kSettleSpeed = 0.002f;        // m/s

  // Home is `anchor` as it sits from `head` now; any move stops.
  void pin(const Pose& head, const Pose& anchor);
  // Home straight ahead of the head (no offset), and move there now.
  void recenter(const Pose& head);
  // One step. `anchor` is the pinned anchor; it changes while a move runs.
  // While `held` (a grab) nothing moves; on release home is where the
  // screen was left. True while moving or waiting to move.
  bool update(const Pose& head, Pose& anchor, float dt, bool held);

  bool moving() const { return moving_; }
  int moves() const { return moves_; }
  // How far the head is from home now (radians; m sideways and up).
  float yawOff() const { return yawOff_; }
  float posOff() const { return posOff_; }
  float heightOff() const { return heightOff_; }
  // Current speed of the anchor's yaw (rad/s), for tests.
  float turnSpeed() const { return yawVel_; }

 private:
  void startFrom(const Pose& anchor);

  // Home in the head's level frame: yaw offset and position offset.
  float homeYaw_ = 0;
  Vec3 homePos_;
  // The anchor and the lead spring: yaw (unwrapped) and position, with
  // their speeds.
  float yaw_ = 0, yawVel_ = 0, leadYaw_ = 0, leadYawVel_ = 0;
  Vec3 pos_, vel_, leadPos_, leadVel_;
  float targetYaw_ = 0;
  Vec3 targetPos_;
  bool moving_ = false, held_ = false, now_ = false;
  // How fast the head turns and moves (smoothed), and the last head seen.
  bool seen_ = false;
  float headYaw_ = 0, turnRate_ = 0, moveRate_ = 0;
  Vec3 headPos_;
  float rest_ = 0;  // s resting outside the zone
  int moves_ = 0;
  float yawOff_ = 0, posOff_ = 0, heightOff_ = 0;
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
  // world-placed where it is, in view.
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
