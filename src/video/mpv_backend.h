// libmpv through its OpenGL render API. mpv decodes (hardware where it can),
// tone maps HDR to SDR and draws subtitles straight into the screen texture.
#pragma once

#include <memory>

#include "video/video_backend.h"

namespace mt {

class MpvBackend : public VideoBackend {
 public:
  MpvBackend();
  ~MpvBackend() override;

  bool init(const VideoOptions& opts, void* (*getProc)(const char*), std::function<void()> wakeup) override;
  void shutdown() override;
  void load(const std::string& url, double startSeconds, const LoadOptions& extra) override;
  using VideoBackend::load;
  void stop() override;
  void poll() override;
  bool frameReady() override;
  void render(const RenderTarget& target) override;
  void reportPresented() override;
  const PlayerState& state() const override;
  PlaybackStats stats() override;
  void setPaused(bool paused) override;
  void seek(double seconds, bool exact) override;
  void seekRelative(double seconds) override;
  void setAudioTrack(int64_t id) override;
  void setSubtitleTrack(int64_t id) override;
  void setSubtitleScale(double scale) override;
  void setSubtitlePosition(int pos) override;
  void setFrameLayout(const std::string& stereoMode, double aspect) override;
  void setSubtitlesInPicture(bool on) override;
  void setVolume(double percent) override;
  void setDisplayFps(double hz) override;
  void setDisplayTiming(int64_t displayNs, int64_t periodNs) override;
  double lastLatenessMs() const override;

  struct Impl;

 private:
  std::unique_ptr<Impl> d_;
};

}  // namespace mt
