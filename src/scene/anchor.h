// Where the screen is placed from: the anchor. Three modes:
//
// - Follow: world-placed; in plane mode it glides back in front after the
//   vehicle turns (YawFollow).
// - Lock: world-placed until Recenter.
// - Pinned: the screen keeps the offset from the head it had when pinned,
//   so it goes wherever the head goes. Lightly smoothed (HeadPin).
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

// A pose held at a fixed offset from the head, smoothed just enough that
// tracking noise does not show. The filter's time constant falls from
// kTauSteady while the head is still to kTauMoving while it turns, so the
// lag stays small when it matters.
class HeadPin {
 public:
  static constexpr float kTauSteady = 0.05f;   // s, head still
  static constexpr float kTauMoving = 0.012f;  // s, head turning fast
  static constexpr float kSlowRate = radians(4);   // rad/s: below this counts as still
  static constexpr float kFastRate = radians(60);  // rad/s: above this the lag is shortest

  // Remembers `target` in head space. With `ease` the offset moves there
  // over a fraction of a second instead of at once.
  void pin(const Pose& head, const Pose& target, bool ease = false);
  // The target for this frame, from the smoothed head.
  Pose update(const Pose& head, float dt);
  const Pose& relative() const { return rel_; }
  const Pose& smoothedHead() const { return head_; }

 private:
  Pose rel_, relTarget_, head_;
  Quat lastRaw_;
  float rate_ = 0;
};

class ScreenAnchor {
 public:
  static constexpr float kGlide = 2.2f;  // s for a follow glide back in front

  // The first head pose seen: the anchor starts there.
  bool valid() const { return valid_; }
  void start(const Pose& head);

  // `followAllowed`: plane mode on, no grab under way, not the Bed preset.
  // Returns true while the anchor moves.
  bool update(const Pose& head, float dt, bool followAllowed);

  // Changes the mode. Pinning keeps the screen where it is now and holds
  // that offset from the head. Leaving Pinned leaves the screen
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
  int follows_ = 0;
};

}  // namespace mt
