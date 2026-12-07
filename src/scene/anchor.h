// Where the screen is placed from: the anchor. Three modes:
//
// - Follow: world-placed; in plane mode it glides back in front after the
//   vehicle turns (YawFollow).
// - Lock: world-placed until Recenter.
// - Pinned: the screen keeps its spot in view, lazily: it stays put while
//   the head looks around it and glides back once it is too far off
//   (HeadPin).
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

// Pinned placement: a spot held in the head's frame, followed lazily.
// The anchor stays world-fixed while the screen sits near its pinned spot
// in view, so the head can look around it. When the screen has been too
// far off for kDwell seconds, it glides all the way back to the pinned
// spot (not just inside the limits) and stops there.
//
// The glide is two critically damped springs in a row: a lead pose
// follows the pinned spot and the anchor follows the lead. The motion
// starts with no jolt, never overshoots and settles in about a second.
// The pinned spot keeps following the head during the glide.
class HeadPin {
 public:
  // Limits, measured in the head's frame between where the screen is and
  // where it was pinned. The Frame shows about 110 degrees across.
  static constexpr float kYawLimit = radians(30);    // left and right
  static constexpr float kPitchLimit = radians(20);  // up and down
  static constexpr float kRollLimit = radians(30);   // head tilted, or lying on one side
  static constexpr float kPosLimit = 0.35f;          // m the head has moved (walking, leaning)
  // Seconds a limit must stay crossed before a glide starts. A glance to
  // the side and back is shorter than this.
  static constexpr float kDwell = 0.35f;
  // Both springs of the glide. At 9 rad/s the screen covers 95% of the
  // way in 0.87 s and 98% in 1.0 s; it is fastest after 0.3 s, at about
  // twice its average speed. Higher is quicker.
  static constexpr float kOmega = 9.0f;  // rad/s
  // The glide ends once this close to the pinned spot and this slow.
  static constexpr float kSettlePos = 0.003f;  // m
  static constexpr float kSettleAngle = radians(0.15f);
  static constexpr float kSettleSpeed = 0.01f;      // m/s
  static constexpr float kSettleTurn = radians(1);  // rad/s

  // Remembers `anchor` in head space; nothing moves.
  void pin(const Pose& head, const Pose& anchor);
  // Pins `target` in head space and glides there now.
  void moveTo(const Pose& head, const Pose& target);
  // One frame. `anchor` moves in place while a glide runs. `screen` is the
  // screen's center in anchor space, so the limits apply to what the eye
  // sees. While `held` (a grab) nothing moves, and on release the spot is
  // pinned where the screen was left. True while moving.
  bool update(const Pose& head, Pose& anchor, Vec3 screen, float dt, bool held);

  const Pose& relative() const { return rel_; }
  bool gliding() const { return gliding_; }
  int glides() const { return glides_; }
  // How far off the screen is now, as the limits measure it (radians, m).
  float yawOff() const { return yawOff_; }
  float pitchOff() const { return pitchOff_; }
  float rollOff() const { return rollOff_; }
  float posOff() const { return posOff_; }

 private:
  void measure(const Pose& head, const Pose& anchor, Vec3 screen);
  void startGlide(const Pose& anchor);

  Pose rel_, lead_;
  // Speed (m/s) and turn (rotation vector, rad/s) of the anchor and lead.
  Vec3 vel_, spin_, leadVel_, leadSpin_;
  bool gliding_ = false, held_ = false;
  bool glideNow_ = false;  // moveTo: glide without waiting for a limit
  float over_ = 0;  // seconds a limit has been crossed
  int glides_ = 0;
  float yawOff_ = 0, pitchOff_ = 0, rollOff_ = 0, posOff_ = 0;
};

class ScreenAnchor {
 public:
  static constexpr float kGlide = 2.2f;  // s for a follow glide back in front

  // The first head pose seen: the anchor starts there.
  bool valid() const { return valid_; }
  void start(const Pose& head);

  // `followAllowed`: plane mode on, no grab under way, not the Bed preset.
  // `held`: a grab is under way (Pinned waits, then pins where the screen
  // was left). Returns true while the anchor moves.
  bool update(const Pose& head, float dt, bool followAllowed, bool held = false);
  // The screen's center in anchor space, for Pinned's limits.
  void setScreenCenter(Vec3 c) { screen_ = c; }

  // Changes the mode. Pinning keeps the screen where it is now and makes
  // that its spot in view. Leaving Pinned leaves the screen
  // world-placed where it is, in view.
  void setMode(Placement m, const Pose& head);
  Placement mode() const { return mode_; }
  bool pinned() const { return mode_ == Placement::Pinned; }
  // Brings the screen back in front, world-placed. Ends Pinned (back to
  // `unpinTo`) unless `keepPinned`, which only brings the room around.
  void recenter(const Pose& head, Placement unpinTo, bool keepPinned = false);
  // Pinned: pin again with the anchor in front of the head (a preset
  // picked while pinned lands where a recenter would put it).
  void repin(const Pose& head);

  // Screen placements are relative to this.
  const Pose& anchor() const { return anchor_; }
  // The world-placed anchor; the environment uses it.
  const Pose& room() const { return room_; }
  // The world anchor's target (for plane mode follow).
  const Pose& target() const { return target_; }
  int follows() const { return follows_; }
  const HeadPin& headPin() const { return pin_; }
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
  HeadPin pin_;
  Vec3 screen_{0, 0, -2.4f};
  int follows_ = 0;
};

}  // namespace mt
