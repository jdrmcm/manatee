// Player controls (scrub bar, transport, track buttons), the quick bar
// under the screen (screen placement on one row; environment, peek,
// brightness and plane mode on the other), the track pickers, the hand dock
// (Back and Menu for hands without buttons), the tracking badge and a short
// notice line.
#pragma once

#include <functional>
#include <memory>

#include "scene/anchor.h"
#include "scene/layers.h"
#include "scene/screen.h"
#include "ui/focus.h"
#include "ui/panel.h"
#include "ui/widgets.h"
#include "video/video_backend.h"

namespace mt {

struct PlayerActions {
  std::function<void()> togglePause;
  std::function<void(double)> skip;
  std::function<void(double t, bool final)> seek;
  std::function<void(int64_t)> selectAudio;
  std::function<void(int64_t)> selectSubtitle;
  std::function<void(double)> subtitleScale;  // delta
  std::function<void(int)> subtitlePosition;  // delta
  std::function<void(Preset)> preset;
  std::function<void()> toggleCurve;
  std::function<void()> recenter;
  std::function<void()> playNext;
  std::function<void()> dismissUpNext;
  std::function<void()> adjust;  // stick changes size and distance until Back
  std::function<void(Environment)> environment;
  std::function<void(int)> brightness;  // steps up or down
  std::function<void()> toggleNight;
  std::function<void()> togglePeek;
  std::function<void()> togglePlane;
  std::function<void()> togglePlacement;  // Follow, Lock, Pinned
  std::function<void()> back;  // hand dock
  std::function<void()> menu;  // hand dock
};

// What the quick bar shows besides the screen placement.
struct ViewState {
  Environment environment = Environment::Void;
  bool passthroughAvailable = false;
  float brightness = 1;
  bool night = false;
  bool peek = false;
  bool plane = false;
  bool follow = true;
  Placement placement = Placement::Follow;
  bool adjusting = false;
};

// Seconds before the end to show Up Next: from a chapter named like the
// credits when the file has one near the end, else `fallback`.
double upNextLead(const std::vector<Chapter>& chapters, double duration, double fallback);

class PlayerUI {
 public:
  enum class Picker { None, Audio, Subtitles };

  explicit PlayerUI(PlayerActions actions);

  // Transparent room above the controls for scrub previews.
  static constexpr int kPreviewHeadroom = 200;
  ui::Panel controls{1280, 224 + kPreviewHeadroom};
  ui::Panel quickBar{1080, 272};
  ui::Panel dock{224, 124};
  ui::Panel badge{150, 150};
  ui::Panel notice{560, 124};
  ui::Panel picker{560, 640};
  ui::Panel upNext{760, 252};

  // The accent changed: colors kept outside the draw calls follow.
  void themeChanged();
  // Pulls state from the player into the widgets.
  void sync(const PlayerState& s, bool curved, int activePreset, const ViewState& v);
  void openPicker(Picker p, const PlayerState& s, ui::FocusManager& focus,
                  std::vector<ui::PointerRouter*> routers, FontSystem& fonts);
  void closePicker(ui::FocusManager& focus, std::vector<ui::PointerRouter*> routers);
  Picker pickerKind() const { return pickerKind_; }

  ui::Node* playButton() const { return play_; }
  ui::ScrubBar* scrub() const { return scrub_; }
  // The visible content of each panel; pointer hits outside it pass through.
  ui::Box* controlsBox() const { return controlsBox_; }
  ui::Box* quickBox() const { return quickBox_; }
  ui::Box* dockBox() const { return dockBox_; }
  ui::Node* badgeButton() const { return badgeButton_; }
  ui::Box* noticeBox() const { return noticeBox_; }
  void setNotice(const std::string& text);
  ui::Node* adjustButton() const { return adjust_; }
  ui::Node* centerButton() const { return center_; }
  ui::Node* planeButton() const { return plane_; }
  ui::Box* pickerBox() const { return pickerBox_; }
  ui::Node* audioButton() const { return audio_; }
  ui::Node* subsButton() const { return subs_; }
  // The comments button: shown for YouTube videos, lit while the panel is open.
  ui::Node* commentsButton() const { return comments_; }
  void setCommentsAvailable(bool on);
  void setCommentsOpen(bool on);
  // A live picture (AirPlay mirroring): no scrub bar or skips, `label`
  // where the time goes, and the middle button ends it.
  void setLive(bool on, const std::string& label = {});
  bool live() const { return live_; }

  // Up Next card: next episode's still, its title, Play and close.
  void setUpNext(const std::string& title, const std::string& detail, const media::ImageRequest& image);
  // 0..1 through the autoplay countdown; negative hides the bar.
  void setUpNextCountdown(float fraction);
  ui::Box* upNextBox() const { return upNextBox_; }
  ui::Node* upNextPlay() const { return upNextPlay_; }

 private:
  void buildControls();
  void buildQuickBar();
  void buildUpNext();
  void buildDock();
  void rebuildPicker(const PlayerState& s);

  PlayerActions act_;
  ui::Box* controlsBox_ = nullptr;
  ui::Box* quickBox_ = nullptr;
  ui::Box* pickerBox_ = nullptr;
  ui::ScrubBar* scrub_ = nullptr;
  ui::Label* time_ = nullptr;
  ui::Label* chapter_ = nullptr;
  ui::Button* play_ = nullptr;
  ui::Button *skipBack_ = nullptr, *skipFwd_ = nullptr;
  bool live_ = false;
  ui::Button* audio_ = nullptr;
  ui::Button* subs_ = nullptr;
  ui::Button* comments_ = nullptr;
  ui::Button* presets_[3] = {};
  ui::Button* curve_ = nullptr;
  ui::Button* adjust_ = nullptr;
  ui::Button* center_ = nullptr;
  ui::Button* envs_[3] = {};
  ui::Button* peek_ = nullptr;
  ui::Button* dimmer_ = nullptr;
  ui::Button* brighter_ = nullptr;
  ui::Button* level_ = nullptr;
  ui::Button* night_ = nullptr;
  ui::Button* plane_ = nullptr;
  ui::Button* follow_ = nullptr;
  ui::Box* dockBox_ = nullptr;
  ui::Button* badgeButton_ = nullptr;
  ui::Box* badgeBox_ = nullptr;
  ui::Box* noticeBox_ = nullptr;
  ui::Label* noticeText_ = nullptr;
  ui::Label* subScaleValue_ = nullptr;
  ui::Box* upNextBox_ = nullptr;
  ui::Button* upNextPlay_ = nullptr;
  ui::Image* upNextImage_ = nullptr;
  ui::Label *upNextTitle_ = nullptr, *upNextDetail_ = nullptr;
  class Countdown;
  Countdown* countdown_ = nullptr;
  Picker pickerKind_ = Picker::None;
  size_t chapterCount_ = size_t(-1);
};

}  // namespace mt
