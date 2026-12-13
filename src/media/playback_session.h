// Reports one playback to the repository: start when the file opens,
// progress every few seconds and on pause or seek, stop when leaving, and
// played at the natural end or on a stop at 90% or later. The position is also saved on the device
// every few seconds, so a kill or power loss loses little.
#pragma once

#include "media/repository.h"

namespace mt::media {

class PlaybackSession {
 public:
  PlaybackSession(Repository* repo, Playable p) : repo_(repo), p_(std::move(p)) {}

  // Call every frame with the player's state. `now` in seconds.
  void update(double now, bool loaded, double position, double duration, bool paused, bool ended);
  // Leaving playback (back, next episode, quit).
  void stop(double position);
  // A progress report in a moment (a remote control changed the volume or
  // a track, and its phone should see it once the player has it).
  void reportSoon() {
    soon_ = true;
    soonAt_ = -1;
  }

  const Playable& playable() const { return p_; }
  bool started() const { return started_; }
  bool endReached() const { return ended_; }
  int reportsSent() const { return reports_; }

  static constexpr double kProgressInterval = 10.0;
  static constexpr double kSaveInterval = 3.0;
  static constexpr double kSoonDelay = 0.5;

 private:
  Repository* repo_;
  Playable p_;
  bool started_ = false, ended_ = false, stopped_ = false;
  bool lastPaused_ = false;
  bool soon_ = false;
  double soonAt_ = -1;
  double lastReport_ = 0, lastPos_ = 0, lastNow_ = 0, lastSave_ = 0, savedPos_ = -1;
  int reports_ = 0;
};

}  // namespace mt::media
