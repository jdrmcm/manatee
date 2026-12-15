// Player controls (scrub bar, times, transport, track buttons), the view
// menu under the screen (the quick bar: environment, passthrough,
// brightness and night on one row; curve, placement and plane mode on the
// other), the track pickers and the environment picker (a grid of
// pictures), the 3D layout picker, subtitles for 180 and 360 degree video,
// the hand dock (Back and Menu for hands without buttons),
// overlay mode's Quit button, the tracking badge and a short notice line.
#pragma once

#include <functional>
#include <memory>

#include "browse/browser.h"
#include "scene/anchor.h"
#include "scene/layers.h"
#include "scene/screen.h"
#include "ui/focus.h"
#include "ui/panel.h"
#include "ui/widgets.h"
#include "video/video_backend.h"
#include "video/video_layout.h"

namespace mt {

struct PlayerActions {
  std::function<void()> togglePause;
  std::function<void(double)> skip;
  std::function<void(double t, bool final)> seek;
  std::function<void(int64_t)> selectAudio;
  std::function<void(int64_t)> selectSubtitle;
  std::function<void(double)> subtitleScale;  // delta
  std::function<void(int)> subtitlePosition;  // delta
  std::function<void(const std::string&)> selectLayout;  // a layout id, "" for Auto
  std::function<void()> toggleCurve;
  std::function<void()> playNext;
  std::function<void()> dismissUpNext;
  std::function<void()> togglePassthrough;
  std::function<void()> openEnvironments;  // the environment picker
  std::function<void(const std::string&)> selectEnvironment;
  std::function<void(int)> brightness;  // steps up or down
  std::function<void(int)> backgroundDim;   // steps up or down (overlay mode)
  std::function<void()> quit;           // overlay mode: the Quit button (the app asks to confirm)
  std::function<void()> toggleNight;
  std::function<void()> togglePlane;
  std::function<void()> togglePlacement;  // Follow, Lock, Pinned
  std::function<void()> resetScreen;      // or undo the last reset, while it offers that
  std::function<void()> back;  // hand dock
  std::function<void()> menu;  // hand dock
};

// What the quick bar shows besides the screen placement.
struct ViewState {
  std::string environmentName = "Void";
  bool passthrough = false;
  bool passthroughAvailable = false;
  float brightness = 1;
  // Overlay mode: the background dim (black behind the screen) takes the
  // place of the environment and passthrough.
  bool dimAvailable = false;
  float backgroundDim = 0;
  bool night = false;
  bool plane = false;
  bool follow = true;
  Placement placement = Placement::Follow;
  // A 180 or 360 degree video is all around: no screen to shape or place,
  // and no environment behind it.
  bool sphere = false;
  // The 3D and 180/360 layout: the one in use, whether the viewer picked
  // it, and what the file says without a pick.
  VideoLayout layout;
  bool layoutPicked = false;
  ResolvedLayout layoutFound;
};

// Seconds before the end to show Up Next: from a chapter named like the
// credits when the file has one near the end, else `fallback`.
double upNextLead(const std::vector<Chapter>& chapters, double duration, double fallback);

class PlayerUI {
 public:
  enum class Picker { None, Audio, Subtitles, Environment, Layout };

  // One entry of the environment picker.
  struct EnvChoice {
    std::string id, name;
    media::ImageRequest thumb;  // invalid: none (Void)
  };
  // What the environment picker lists, and the current one. Rebuilds it
  // if it is open.
  void setEnvironments(std::vector<EnvChoice> list, const std::string& current);

  explicit PlayerUI(PlayerActions actions);

  // Transparent room above the controls for scrub previews.
  // Panel sizes in pixels; the app shows them at a fixed number of pixels
  // per degree, so they keep their size in view whatever the screen's.
  static constexpr int kPreviewHeadroom = 190;
  static constexpr int kControlsH = 196;  // the controls' texture below the headroom
  ui::Panel controls{800, kControlsH + kPreviewHeadroom};
  ui::Panel quickBar{740, 470};
  ui::Panel dock{224, 124};
  ui::Panel quit{380, 124};  // overlay mode: Quit, under the lower right corner
  ui::Panel badge{150, 150};
  ui::Panel notice{600, 124};
  ui::Panel picker{760, 640};
  ui::Panel upNext{700, 290};  // room for a detail of two lines
  ui::Panel subtitles{1240, 420};  // over a 180 or 360 degree video

  // The accent changed: colors kept outside the draw calls follow.
  void themeChanged();
  // Pulls state from the player into the widgets.
  void sync(const PlayerState& s, bool curved, const ViewState& v);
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
  ui::Box* quitBox() const { return quitBox_; }
  // Quit acts on a press held for kQuitHoldS, not on a click.
  ui::Button* quitButton() const { return quitButton_; }
  static constexpr float kQuitHoldS = 0.5f;
  ui::Node* badgeButton() const { return badgeButton_; }
  ui::Box* noticeBox() const { return noticeBox_; }
  void setNotice(const std::string& text);
  // The first tile, where focus lands when the quick bar opens.
  ui::Node* quickFirst() const { return dimTile_ && dimTile_->visible ? static_cast<ui::Node*>(dimLess_) : env_; }
  ui::Node* planeButton() const { return plane_; }
  ui::Node* resetButton() const { return reset_; }
  // The Reset screen tile offers Undo instead.
  void setResetUndo(bool on);
  ui::Node* environmentButton() const { return env_; }
  ui::Box* pickerBox() const { return pickerBox_; }
  ui::Node* audioButton() const { return audio_; }
  ui::Node* subsButton() const { return subs_; }
  ui::Node* layoutButton() const { return layoutButton_; }
  // The subtitle line over a 180 or 360 degree video; `scale` as the
  // subtitle picker's Size.
  void setSubtitle(const std::string& text, float scale);
  ui::Box* subtitleBox() const { return subtitleBox_; }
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
  void syncLayoutPicker();

  PlayerActions act_;
  ui::Box* controlsBox_ = nullptr;
  ui::Box* quickBox_ = nullptr;
  ui::Box* pickerBox_ = nullptr;
  ui::ScrubBar* scrub_ = nullptr;
  ui::Label* time_ = nullptr;
  ui::Label* remaining_ = nullptr;
  ui::Label* chapter_ = nullptr;
  ui::Button* play_ = nullptr;
  ui::Button *skipBack_ = nullptr, *skipFwd_ = nullptr;
  bool live_ = false;
  ui::Button* audio_ = nullptr;
  ui::Button* subs_ = nullptr;
  ui::Button* layoutButton_ = nullptr;
  ui::Button* comments_ = nullptr;
  ui::Tile* curve_ = nullptr;
  ui::Tile* passthrough_ = nullptr;
  ui::Tile* env_ = nullptr;
  std::vector<EnvChoice> envChoices_;
  std::string envCurrent_;
  ui::Button* dimmer_ = nullptr;
  ui::Button* brighter_ = nullptr;
  ui::Label* level_ = nullptr;
  ui::Box* dimTile_ = nullptr;
  ui::Button* dimLess_ = nullptr;
  ui::Button* dimMore_ = nullptr;
  ui::Label* dimValue_ = nullptr;
  ui::Tile* night_ = nullptr;
  ui::Tile* plane_ = nullptr;
  ui::Tile* follow_ = nullptr;
  ui::Tile* reset_ = nullptr;
  ui::Box* dockBox_ = nullptr;
  ui::Box* quitBox_ = nullptr;
  ui::Button* quitButton_ = nullptr;
  ui::Button* badgeButton_ = nullptr;
  ui::Box* badgeBox_ = nullptr;
  ui::Box* noticeBox_ = nullptr;
  ui::Label* noticeText_ = nullptr;
  ui::Label* subScaleValue_ = nullptr;
  ui::Box* subtitleBox_ = nullptr;
  ui::Label* subtitleText_ = nullptr;
  // The layout picker while it is open: Auto, the switches for Flat, 180
  // and 360 and for the eyes, and the two toggles for 3D.
  ui::ListItem* layoutAuto_ = nullptr;
  browse::ActionButton* layoutKinds_[3] = {};
  browse::ActionButton* layoutEyes_[3] = {};
  ui::Row *layoutHalf_ = nullptr, *layoutSwap_ = nullptr;
  float frameAspect_ = 0;
  VideoLayout layout_;
  bool layoutPicked_ = false;
  ResolvedLayout layoutFound_;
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
