// Video playback behind a small interface. The mpv backend is the only one
// today; a Vulkan or platform-decoder backend can replace it without
// touching the screen, UI or input code.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "gfx/shader.h"

namespace mt {

struct Track {
  int64_t id = 0;
  std::string type;  // "audio", "sub", "video"
  std::string title, lang, codec, profile;
  int channels = 0;
  bool selected = false;
  bool external = false;
  bool isDefault = false;
  bool forced = false;
};

struct Chapter {
  double time = 0;
  std::string title;
};

struct PlayerState {
  bool loaded = false;
  bool paused = false;
  bool ended = false;
  bool buffering = false;
  double position = 0, duration = 0, cachedUntil = 0;
  int videoWidth = 0, videoHeight = 0;
  double videoAspect = 16.0 / 9.0;
  double frameAspect = 0;     // the file's own, whatever setFrameLayout says; 0 unknown
  std::string stereoMode;     // how the file says its eyes are packed (mpv's names: "sbs2l")
  std::vector<Track> tracks;
  std::vector<Chapter> chapters;
  double subScale = 1.0;
  int subPos = 100;
  std::string subText;        // the subtitle line now, "" for none or a picture
  std::string title;
  std::string error;
};

struct PlaybackStats {
  int64_t frameDrops = -1;    // frames the output dropped (mpv frame-drop-count)
  int64_t decoderDrops = -1;  // frames the decoder dropped
  int64_t delayedFrames = -1; // vo-delayed-frame-count
  double avsync = 0;          // audio minus video, seconds
  double totalAvsyncChange = 0;
  double containerFps = 0, estimatedFps = 0, displayFps = 0;
  std::string hwdec, videoCodec, pixelFormat, hwPixelFormat;
};

// Extra input for one load: HTTP headers for the stream and subtitle
// requests, and subtitle files to add next to the embedded tracks.
struct LoadOptions {
  std::vector<std::string> headers;  // "Name: value"
  struct Subtitle {
    std::string url, title, lang;
    bool select = false;
  };
  std::vector<Subtitle> subtitles;
  // Sound from a separate stream or file (YouTube's picture and sound come
  // apart), opened alongside as an external audio track.
  std::string audioFile;
  // Embedded subtitle language to prefer ("eng"), or subtitles off.
  std::string subtitleLanguage;
  bool subtitlesOff = false;
  // A live stream from this machine (AirPlay): no cache, frames shown as
  // soon as they are decoded, sound and picture each as they come.
  bool live = false;
  // Seconds of sound mpv buffers for a live stream (audio-buffer).
  double liveAudioBuffer = 0.03;
  // Bits per sample of the video, from the server; 0 unknown. Lets the
  // decode policy pick software before mpv reads the stream.
  int videoBitDepth = 0;
  // Called once the file is open, before tracks are selected, with its
  // tracks (external subtitles not yet added). Set an audio id to select
  // (> 0), a subtitle id (> 0) or 0 for none; -1 leaves mpv's choice.
  std::function<void(const std::vector<Track>&, int64_t& aid, int64_t& sid)> pickTracks;
};

struct VideoOptions {
  std::string hwdec;          // empty: settings file, then defaultHwdec()
  bool autoHwdec = false;     // hwdec is the default: apply the decode policy
  bool mute = false;          // ao=null
  bool linearOutput = true;   // target sRGB textures: mpv writes linear light
  std::string extra;          // "key=value,key=value" passed to mpv
  bool timed = false;         // frames wait for their display frame (setDisplayTiming)
};

class VideoBackend {
 public:
  virtual ~VideoBackend() = default;

  // Needs the GL context current. `wakeup` may be called from any thread
  // when the backend wants the main loop to run (new frame, events).
  virtual bool init(const VideoOptions& opts, void* (*getProc)(const char*), std::function<void()> wakeup) = 0;
  virtual void shutdown() = 0;
  virtual void load(const std::string& url, double startSeconds, const LoadOptions& extra) = 0;
  void load(const std::string& url, double startSeconds) { load(url, startSeconds, LoadOptions{}); }
  // Stops and unloads the current file.
  virtual void stop() = 0;

  // Handles pending events. Call once per loop iteration.
  virtual void poll() = 0;
  // True when a new video frame is ready to draw.
  virtual bool frameReady() = 0;
  // Draws the current frame into `target`, filling it.
  virtual void render(const RenderTarget& target) = 0;
  // Tells the backend a frame went to the display.
  virtual void reportPresented() = 0;

  virtual const PlayerState& state() const = 0;
  virtual PlaybackStats stats() = 0;

  virtual void setPaused(bool paused) = 0;
  virtual void seek(double seconds, bool exact) = 0;
  virtual void seekRelative(double seconds) = 0;
  virtual void setAudioTrack(int64_t id) = 0;
  virtual void setSubtitleTrack(int64_t id) = 0;  // 0 turns subtitles off
  virtual void setSubtitleScale(double scale) = 0;
  virtual void setSubtitlePosition(int pos) = 0;  // 0..150, 100 = bottom
  // How the eyes are packed, in mpv's names ("sbs2l"; "mono" for one picture
  // whatever the file says), so subtitles are drawn once for each eye, and
  // the aspect to show the whole frame at (0: the file's own). An empty
  // mode leaves both to the file.
  virtual void setFrameLayout(const std::string& stereoMode, double aspect) {}
  // False: no subtitles in the picture; PlayerState::subText still has the
  // line.
  virtual void setSubtitlesInPicture(bool on) {}
  virtual void setVolume(double percent) = 0;
  // The display's refresh rate, for frame timing (XR: the headset's).
  virtual void setDisplayFps(double hz) {}
  // With VideoOptions::timed: when a frame drawn now reaches the display
  // (CLOCK_MONOTONIC, ns) and the display period. frameReady() then keeps a
  // frame back until the display frame nearest its time.
  virtual void setDisplayTiming(int64_t displayNs, int64_t periodNs) {}
  // How late the last frame drawn reaches the display against its time, ms.
  virtual double lastLatenessMs() const { return 0; }
};

}  // namespace mt
