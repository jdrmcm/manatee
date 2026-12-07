#include "media/playback_session.h"

#include <cmath>

namespace mt::media {

void PlaybackSession::update(double now, bool loaded, double position, double duration, bool paused, bool ended) {
  if (stopped_ || !loaded) return;
  if (!started_) {
    started_ = true;
    repo_->reportStart(p_, position, paused);
    ++reports_;
    lastReport_ = now;
    lastPaused_ = paused;
    lastPos_ = position;
    lastNow_ = now;
    lastSave_ = now;
    return;
  }
  if (ended && !ended_) {
    ended_ = true;
    double end = duration > 0 ? duration : position;
    repo_->reportStop(p_, end);
    repo_->setPlayed(p_.item.id, true, nullptr);
    reports_ += 2;
    stopped_ = true;
    return;
  }
  // A jump the clock does not explain is a seek.
  double expected = lastPos_ + (paused ? 0 : now - lastNow_);
  bool seeked = std::fabs(position - expected) > 4.0;
  lastPos_ = position;
  lastNow_ = now;
  if (soon_ && soonAt_ < 0) soonAt_ = now + kSoonDelay;
  bool soon = soon_ && now >= soonAt_;
  if (paused != lastPaused_ || seeked || soon || now - lastReport_ >= kProgressInterval) {
    soon_ = false;
    repo_->reportProgress(p_, position, paused);
    ++reports_;
    lastReport_ = now;
    lastSave_ = now;
    savedPos_ = position;
    lastPaused_ = paused;
  } else if (now - lastSave_ >= kSaveInterval && std::fabs(position - savedPos_) > 0.5) {
    repo_->savePosition(p_, position);
    lastSave_ = now;
    savedPos_ = position;
  }
}

void PlaybackSession::stop(double position) {
  if (stopped_) return;
  stopped_ = true;
  if (!started_) return;
  repo_->reportStop(p_, position);
  ++reports_;
}

}  // namespace mt::media
