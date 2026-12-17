// The core shared by every front end: owns playback, the screen, the UI
// panels, the library browser and input handling. A front end feeds it
// InputFrames, lets it draw into its surfaces, then shows the resulting
// SceneFrame.
#pragma once

#include <atomic>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

#include "app/panel_host.h"
#include "app/player_ui.h"
#include "browse/browser.h"
#if MANATEE_YOUTUBE
#include "browse/youtube_comments.h"
#endif
#include "core/config.h"
#include "core/tasks.h"
#include "gfx/backdrop_pass.h"
#include "gfx/font.h"
#include "gfx/painter.h"
#include "gfx/panorama.h"
#include "gfx/post.h"
#include "input/gestures.h"
#include "gfx/texture_cache.h"
#include "input/input.h"
#include "media/airplay.h"
#include "media/cache_store.h"
#include "media/jellyfin_remote.h"
#include "media/library_repository.h"
#include "media/mpris.h"
#include "media/volumes.h"
#include "media/playback_session.h"
#include "scene/anchor.h"
#include "scene/environments.h"
#include "scene/focus_fade.h"
#include "scene/layers.h"
#include "scene/screen.h"
#include "scene/sphere_view.h"
#include "scene/tracking.h"
#include "ui/focus.h"
#include "ui/panel.h"
#include "video/still_cache.h"
#include "video/video_backend.h"
#include "video/video_layout.h"

namespace mt {

// What was playing when the app went away (session lost), to open again.
struct ResumeState {
  std::string media;   // a file given on the command line
  std::string itemId;  // a library item
  double position = 0;
  bool valid() const { return !media.empty() || !itemId.empty(); }
};

// How much of the app the user can see (XR session state, desktop window).
enum class Lifecycle { Focused, Visible, Hidden };

struct AppOptions {
  std::string media;          // file path or URL; empty opens the library
  double start = 0;
  VideoOptions video;
  std::string configDir;      // empty: XDG default
  std::string cacheDir;       // empty: <configDir>/cache with --config-dir, else XDG cache
  std::string devSession;     // development session file to sign in with
  bool offline = false;       // never touch the network (downloads only)
  bool mediaKeys = true;      // media keys and headphone buttons, over D-Bus
  bool showControlsAtStart = true;
  ResumeState resume;         // reopen this, paused
  // Text on the system clipboard (desktop); unset where there is none.
  std::function<std::string()> clipboard;
};

class App : public browse::BrowserHost {
 public:
  App();
  ~App();

  // GL context must be current. `wake` may be called from any thread.
  bool init(const AppOptions& opts, SurfaceFactory* surfaces, void* (*getProc)(const char*),
            std::function<void()> wake);
  void shutdown();

  void update(const InputFrame& in);
  // Draws video and panels into their surfaces when they changed.
  // Returns true if anything was drawn.
  bool renderSurfaces();
  // What renderSurfaces did to the video surface, for the frame log.
  struct VideoDraw {
    bool drawn = false;
    int image = -1;        // swapchain image index, -1 for a plain texture
    uint64_t seq = 0;      // the frame log's "D" line for it carries code and checksum
    double position = 0;   // mpv time-pos when drawn
    double late = 0;       // ms the picture reaches the display after its time
  };
  const VideoDraw& videoDraw() const { return videoDraw_; }
  Surface* videoSurface() const { return screenSurface_.get(); }
  // Call after the frame reached the display.
  void presented();

  const SceneFrame& scene() const { return scene_; }
  // True while animations, drags or playback need frames. When false a
  // desktop front end can sleep until input or a wake call.
  bool needsFrames() const;
  bool quitRequested() const { return quit_; }
  void requestQuit() { quit_ = true; }

  VideoBackend& video() { return *video_; }
  const ScreenPlacement& placement() const { return placement_; }
  void toggleCurve();
  // Scripts: the screen's width in meters (as a corner drag would set it).
  void setScreenWidth(float meters);
  // Brings the screen back in front (a held stick click, R). Pinned stays
  // pinned. `fromRuntime`: the runtime moved its origin; a pinned screen
  // stays where it is in view and only the room comes round.
  void recenter(bool fromRuntime = false);
  // The view menu's Reset screen: the default size and distance, centered
  // in front of the head, level and facing it, keeping its shape and the
  // placement mode. It glides there. For a few seconds after, the same
  // tile undoes it.
  void resetScreen();
  void undoResetScreen();
  void resetOrUndoScreen() { resetUndoable() ? undoResetScreen() : resetScreen(); }
  // Scripts: the screen's center (anchor space, meters) and roll (degrees).
  void placeScreen(Vec3 center, float rollDeg);
  // Overlay mode: whether this pointer's ray is on Manatee (a panel, the
  // screen or a handle) as the app last saw it, after its filters.
  bool pointerOnManatee(int id) const {
    return id >= 0 && id < 3 && pointers_[id].isActive && pointers_[id].hasHit;
  }
  bool resetUndoable() const { return resetUndo_.until > time_; }
  // Scripts: a SCREEN line with the screen's place and size.
  void printScreen();
  void saveConfig();

  // True while a text field wants typed characters (desktop keyboard).
  bool wantsText() const;
  bool browsing() const { return mode_ == Mode::Browse; }

  // Sleep and wake. Hidden pauses playback and saves the position; Visible
  // keeps playing but takes no input.
  void setLifecycle(Lifecycle l);
  Lifecycle lifecycle() const { return lifecycle_; }
  // XR: show nothing until the session first gets focus, then fade in.
  void hideUntilFocused() { focusFade_ = FocusFade(false); }
  // Pauses, saves and says what to reopen (before the app is destroyed).
  ResumeState suspend();

  // Plane mode, environment and comfort. Each is remembered.
  void setPlaneMode(bool on) override;
  bool planeMode() const { return planeMode_; }
  void setFollow(bool on);
  // Follow, Lock or Pinned. Follow and Lock are remembered apart from
  // Pinned (plane.follow, screen.pinned).
  Placement placementMode() const;
  void setPlacement(Placement p) override;
  // The environment by id (scene/environments.h; kVoidEnvironment for
  // none), view.env. Switching fades out, loads, and fades in.
  void setEnvironment(const std::string& id) override;
  // Passthrough on top of the environment (view.passthrough); off brings
  // the environment back.
  void setPassthrough(bool on) override;
  // The environment dims further while a film plays (view.envdim).
  void setEnvironmentDim(bool on) override;
  // Looks for environments again (new user folders).
  void refreshEnvironments();
  // Opens the environment picker over the quick bar.
  void openEnvironmentPicker();
  void stepBrightness(int steps);
  // Overlay mode: the background dim behind the screen, 0 to 1 in quarter steps.
  // Starts off each run and is not saved.
  void stepBackgroundDim(int steps);
  void setNight(bool on);
  // Controller rays point 30 degrees higher while on (ray.tilt).
  void setRayTilt(bool on) override;
  bool rayTilt() const { return rayTilt_.on(); }
  // A short line over the top of the screen that fades after a moment.
  void showNotice(const std::string& text);
  void setQuickBar(bool show);
  const HeadStabilizer& stabilizer() const { return stab_; }
  void setStabilizerBypass(bool on) { stab_.setBypass(on); }
  // Scripts: one VIEW line with the comfort and tracking state.
  void printView();
  // Scripts: a CSV line per frame with the head and where the screen sits
  // in view.
  bool startTrace(const std::string& path);
  void stopTrace();
  // The headset's refresh rate, for mpv's frame timing.
  void setDisplayRate(double hz);
  // XR: when what is drawn now reaches the display (CLOCK_MONOTONIC, ns).
  void setDisplayTiming(int64_t displayNs, int64_t periodNs);
  bool playing() const { return mode_ == Mode::Play; }
  // Nothing loading: no pending images, requests or transitions.
  bool idle() const;
  browse::Browser* browser() { return browser_.get(); }
  ui::FocusManager& focus() { return focus_; }
  TextureCache* textures() { return textures_.get(); }
  // Saves what the big screen shows (browser or video) at its own
  // resolution. Desktop and headless only.
  bool saveScreen(const std::string& path);
  // Scripts: open an item's page, or play it, by id.
  void scriptOpen(const std::string& id, bool play);
  // Scripts: pick a track as the player's lists do; open a list.
  void scriptPickTrack(bool audio, int64_t id);
  void scriptOpenPicker(const std::string& kind);  // audio, sub or layout
  // The 3D or 180/360 layout of the video playing, by id (layoutId), or
  // "" for what the file says. Kept for the file.
  void setVideoLayout(const std::string& id);
  // Scripts: a LAYOUT line with the layout in use and how it shows.
  void printLayout();
#if MANATEE_YOUTUBE
  // Scripts: press the player's Comments button (a YouTube video playing).
  void scriptComments();
#endif
  // Scripts: queue an item (movie, episode, season or show) for download.
  void scriptDownload(const std::string& id);
  // Scripts: no download queued or running.
  bool downloadsIdle() const;
  // Scripts: look up an address and play or download it (prints a URL line).
  void scriptUrl(const std::string& url, bool download);
  media::LibraryRepository* library() { return repo_.get(); }
  // Scripts in XR: the screen's pose (runtime space) and size.
  Pose scriptScreenPose() const { return {geom_.pose.position + offset_, geom_.pose.orientation}; }
  Vec2 scriptScreenSize() const { return {geom_.width, geom_.height}; }
  // Milliseconds the last update() took, for scripts.
  double lastWorkMs() const { return lastWorkMs_; }

  // BrowserHost
  media::Repository* repo() override { return repo_.get(); }
  net::Transport& transport() override { return *transport_; }
  MainQueue& mainQueue() override { return mainQueue_; }
  const std::string& deviceId() override { return deviceId_; }
  void play(const media::Item& item, bool fromStart) override;
  void playFrom(const media::Item& item, double seconds) override;
  void signedIn(const media::Session& s) override;
  void signOut() override;
  void signIn() override;
  void welcomeSeen() override;
  void playFile(const std::string& path) override;
  std::vector<media::LocalPlace> localPlaces() const override;
  StillCache* stills() override { return stills_.get(); }
  std::string pickedLayout(const std::string& path) const override;
  double now() const override { return time_; }
  const media::Session* jellyfinSession() const override { return session_.valid() ? &session_ : nullptr; }
  void seerrLinked(const media::SeerrSession& s) override;
  std::vector<std::string> seerrAddresses() const override;
  Addresses addresses() const override;
  uint64_t addressesVersion() const override { return addressesVersion_; }
  void setAddresses(const Addresses& a, std::function<void(const std::string&)> done) override;
#if MANATEE_YOUTUBE
  media::MediaTools* mediaTools() override { return tools_.get(); }
#endif
  std::string clipboardText() override { return opts_.clipboard ? opts_.clipboard() : std::string(); }
  std::string playError(const std::string& itemId) const override {
    return itemId == playErrorId_ ? playError_ : std::string();
  }
  Prefs prefs() const override;
  uint64_t prefsVersion() const override { return prefsVersion_; }
  // Sets the accent everywhere at once and remembers it (ui.accent).
  void setAccent(const std::string& id) override;
  // downloads.background and downloads.charger (media/background.h).
  void setBackgroundDownloads(bool on) override;
  void setFinishOnCharger(bool on) override;
  int64_t backgroundSince() const override;
  void backgroundSeen() override;
  uint64_t castVersion() const override {
    uint64_t v = castVersion_ + (jfRemote_ ? jfRemote_->version() : 0) + (airplay_ ? airplay_->version() : 0);
#if MANATEE_YOUTUBE
    v += lounge_ ? lounge_->version() : 0;
#endif
    return v;
  }
#if MANATEE_YOUTUBE
  void setYoutubeCookies(bool on) override;
  CastStatus castStatus() const override;
  media::Lounge* lounge() override { return lounge_.get(); }
  void setCasting(bool on) override;
  void forgetPhones() override;
  void castLinkOpen(bool open) override;
  // Scripts: the cast state in one line, and the state code the phone sees.
  std::string scriptCastLine() const;
  int scriptCastState() const { return media::lounge::stateCode(castView()); }
#endif
  JellyfinCast jellyfinCast() const override;
  void setJellyfinCasting(bool on) override;
  // Scripts: casting from the Jellyfin apps in one line, and whether it is
  // in a state: connected, playing, paused, loading or none.
  std::string scriptJellyfinCastLine() const;
  bool scriptJellyfinCastIs(const std::string& state) const;
  AirplayStatus airplayStatus() const override;
  void setAirplay(bool on) override;
  // Scripts: AirPlay in one line, and whether it is in a state: off,
  // running, ready, mirroring, viewing (the player shows the phone),
  // stopped (not running).
  std::string scriptAirplayLine() const;
  bool scriptAirplayIs(const std::string& state) const;

 private:
  enum class Mode { Browse, Starting, Play };
  struct PointerCtx {
    ui::PointerRouter router;
    enum class Target { None, Panel, Screen, Corner, Browser, Bar } target = Target::None;
    HostedPanel* panel = nullptr;
    ScreenGeometry::Handle handle;  // the corner handle under the ray last frame
    bool selectWas = false, grabWas = false;
    bool pendingClick = false;
    Vec3 pressDir;
    float pressT = 0;
    bool manipulating = false;
    Vec3 hitPoint, hitNormal;
    float hitT = 0;
    bool hasHit = false;
    Vec3 lastDir, prevDir;
    bool moved = false;  // the ray turned this frame
    double lastMove = -100;
    bool isActive = false;
    bool drawRay = true;
    float shown = 1;  // the front end's fade for its ray and cursor
    bool selectDown = false;
    bool browserPress = false;  // the press went to a browser node
    Vec3 origin, dir;
    PointerSource source = PointerSource::Controller;
    Ray pressRay;
    bool active() const { return isActive; }
  };

  void handlePointer(const PointerState& p, PointerCtx& ctx, float dt);
  // Before a directional step: focus the item under a ray that moved since
  // the last step, so the stick carries on from where the ray was.
  void focusFromHover();
  // The corner handle under a screen point, with hysteresis for this
  // pointer.
  ScreenGeometry::Handle handleFor(const PointerCtx& ctx, Vec2 local) const;
  // Starts turning the screen by a corner's ring (a quick second press on
  // the ring sets it level).
  void beginRotate(const PointerState& p, PointerCtx& ctx, Vec2 local);
  // A light tick on a controller (a turn step).
  void tick(const PointerState& p);
  void updateTracking(const InputFrame& in, float dt);
  void markSurfacesDirty();
  Vec3 tint() const;
  void writeTrace(const InputFrame& in);
  // Each frame: fades between environments and uploads a panorama.
  bool stepEnvironment(float dt);
  void handleKey(NavKey k);
  void handleBrowseKey(NavKey k);
  void layoutPanels();
  void buildScene();
  void showControls(bool show);
  void touchActivity() { lastActivity_ = time_; }
  void ensureScreenSurface();
  // Each frame: the layout from the viewer's pick, the file and its name;
  // what mpv and the panels need to know of it.
  void updateLayout(const PlayerState& st);
  void beginLayout(const media::Item& item, const std::string& path);  // a new video
  // A 180 or 360 degree video is all around: no screen.
  bool sphere() const { return mode_ == Mode::Play && immersive_ && layout_.layout.spherical(); }
  // The screen as it shows; with a video all around, a flat stand-in of the
  // default size that the panels hang on.
  ScreenGeometry shownGeometry() const;
  void ensureBrowserSurface();
  void updateFocusScopes();
  std::vector<ui::PointerRouter*> routers();
  // Browser pixels for a point on the screen, from its surface coordinates.
  Vec2 browserPx(Vec2 local) const;
  bool scrollBrowserAt(Vec2 px, Vec2 delta);

  // `key` names the local store when there is no session (downloads and
  // YouTube only).
  void openRepository(const media::Session& s, const std::string& key = {});
  // With no session: the store of the last library used, else "local".
  void openLocalRepository();
  // The first page with no session: home over library downloads, the
  // YouTube tab once YouTube was used, else sign-in.
  void showStartPage();
  void repositoryModeChanged();
  void startPlayback(media::Playable p);
  void stopPlayback();
  void rememberTrack(bool audio, int64_t id);
  void updatePlayback(float dt);
  void playNext();
  void showUpNext(bool show);
  // The comments beside the screen, for a YouTube video playing. The
  // Comments button toggles them; `takeFocus` moves focus in once the
  // first comment comes. Closed with the button or the panel's close
  // button (`byUser`), they stay closed for the next video; closed by
  // Back or when playback ends, they open again with the next YouTube
  // video this session.
  void toggleComments();
  void openComments(bool takeFocus);
  void closeComments(bool byUser);
  bool focusInComments() const;
  // The YouTube id of the video playing, else empty (always empty without
  // MANATEE_YOUTUBE; the comment calls above then do nothing).
  std::string youtubePlaying() const;
#if MANATEE_YOUTUBE
  // Casting from a phone (media/lounge.h): messages from the bind channel,
  // what they ask of the player, the player as the phone sees it, and the
  // state reports.
  void castMessages(const std::vector<media::lounge::Message>& msgs);
  void castAct(const media::lounge::Action& a);
  void castOpen(const std::string& videoId, double at);
  media::lounge::PlayerView castView() const;
  void updateCastWanted();
#endif
  // Each frame: what the cast targets want to hear about the player.
  void castTick();
  // Casting from the Jellyfin apps (media/jellyfin_remote.h): a command
  // from a phone, the entry of its queue to open, what the reports carry,
  // and the tracks it asked for once the file is open.
  void jellyfinMessage(const media::jfremote::Message& m);
  void jellyfinPlaystate(const media::jfremote::Message& m);
  void jellyfinGeneral(const media::jfremote::Message& m);
  void jellyfinOpen(int64_t startTicks, const std::string& sourceId, int audio, int subtitle);
  media::PlayerReport jellyfinReport(const media::Playable& p) const;
  bool jellyfinFollows() const;  // the item playing is the queue's entry
  void jellyfinTracks();
  void jellyfinSetTrack(bool audio, int streamIndex, bool remember);
  std::vector<media::jfremote::TrackRef> trackRefs(bool audio) const;
  void setVolume(int volume, bool muted);
  bool previewAt(double t, ui::Preview& out);
  // What both the Jellyfin apps and media buttons ask of the player. The
  // caller checks that something is loaded.
  void remotePause();
  void remotePlay();
  void remotePlayPause();
  void remoteSeek(double seconds);
  void remoteSeekBy(double seconds);
  void remoteNext();      // the queue's next entry, else the next episode
  void remotePrevious();  // the entry before, or back to the start
  bool remoteHasNext() const;
  // Media buttons (media/mpris.h): a button, and the player as the buses
  // see it.
  void mediaCommand(const media::mpris::Command& c);
  void pushMediaState();
  bool mediaLoaded() const;  // something a button can act on
  // The phone's YouTube list has an entry `step` places from the video
  // playing, and playing that one. Nothing without MANATEE_YOUTUBE.
  bool castHas(int step) const;
  void castStep(int step);
  // AirPlay (media/airplay.h): an event from the receiver, and opening the
  // player on the phone's picture from any page.
  void airplayEvent(const media::airplay::Event& e);
  void airplayOpen();

  AppOptions opts_;
  SurfaceFactory* surfaces_ = nullptr;
  std::unique_ptr<VideoBackend> video_;
  FontSystem fonts_;
  Painter painter_;
  std::unique_ptr<PlayerUI> ui_;
  ui::FocusManager focus_;
  Config config_;
  std::string configPath_;
  PanelHost panels_;
  HostedPanel *controlsH_ = nullptr, *quickH_ = nullptr, *pickerH_ = nullptr, *upNextH_ = nullptr;
  HostedPanel *dockH_ = nullptr, *badgeH_ = nullptr, *noticeH_ = nullptr;
  HostedPanel* quitH_ = nullptr;  // overlay mode only
  HostedPanel* subtitlesH_ = nullptr;  // 180/360 video only
#if MANATEE_YOUTUBE
  std::unique_ptr<browse::yt::CommentsPanel> comments_;
  HostedPanel* commentsH_ = nullptr;
  bool commentsOver_ = false;  // over the screen, not beside it (fitSidePanel)
  bool commentsKept_ = false;  // open again for the next YouTube video this session
  ui::Smoothed commentsFade_{0, 0.12f};
#endif

  // Tracking and plane mode
  HeadStabilizer stab_;
  ScreenAnchor anchors_;
  bool planeMode_ = false, followOn_ = true;
  bool pinnedAtStart_ = false;
  uint64_t prefsVersion_ = 1;
  int64_t backgroundSince_ = 0;  // downloads.background_since when the run started
  Vec3 offset_;              // app world to runtime space
  RayFilter rayFilters_[3];
  PointFilter originFilters_[3];
  // Click stability: the ray held at a trigger press (see smoothing::kClickHold).
  struct ClickHold {
    bool selectWas = false;
    double until = -1;
    Ray ray;
  } clickHold_[3];
  // The shown screen follows a drag closely (smoothing::kDragEase) until
  // it has settled on the target after the release.
  bool dragSettling_ = false;
  double lastDragAt_ = -100;
  RayTilt rayTilt_;
  std::FILE* trace_ = nullptr;
  Lifecycle lifecycle_ = Lifecycle::Focused;
  bool pauseOnLoad_ = false;
  double resumeAt_ = -1;

  // Environment and comfort
  std::vector<EnvironmentInfo> envs_;
  std::string envId_ = kVoidEnvironment;       // chosen (view.env)
  std::string envShownId_ = kVoidEnvironment;  // loaded or loading
  bool passthroughOn_ = false;                 // view.passthrough
  bool envDim_ = true;                         // view.envdim
  Panorama pano_;
  ui::Smoothed envFade_{0, 0.1f};  // 0..1: out on a switch, in once loaded
  std::string envUserDir_, envThumbDir_;
  uint64_t envVersion_ = 1;  // goes up when the list or a thumbnail changes
  float brightness_ = 1.0f;
  bool dimAvailable_ = false;
  float backgroundDim_ = 0;
  bool night_ = false;
  bool passthroughAvailable_ = false;
  ui::Smoothed passthrough_{0, 0.16f};
  ui::Smoothed ambient_{1, 0.8f};  // 1, or 0 while a film plays
  double lastNavAt_ = -100;  // last directional step (stick, d-pad, keys)
  bool handsSeen_ = false;
  double handsLastSeen_ = -100;
  TintPass tintPass_;
  // The blurred world behind each panel (ui/style.h), and
  // what it was made from, to make it again when that changes.
  struct BackdropKey {
    unsigned panorama = 0;
    float level = -1, passthrough = -1;
    Vec3 eye, at;
    Quat turn;
    bool play = false;
  };
  BackdropPass backdropPass_;
  std::unordered_map<const void*, BackdropKey> backdropKeys_;
  BehindView behindFor(const Pose& pose, float width, float height, float radius, bool occluded) const;
  void checkBackdrop(const void* key, const Pose& pose, bool& dirty);
  void setBackdropFor(const void* key, int w, int h, const BehindView& v);

  // Library
  MainQueue mainQueue_;
  std::unique_ptr<net::Transport> transport_;
  media::CacheStore store_;
  std::unique_ptr<media::ImageLoader> images_;
  std::unique_ptr<TextureCache> textures_;
  std::unique_ptr<StillCache> stills_;
  std::unique_ptr<media::SystemVolumes> volumeSource_;
  std::unique_ptr<media::VolumeList> volumes_;
#if MANATEE_YOUTUBE
  std::unique_ptr<media::MediaTools> tools_;  // before repo_: the repository uses it
  std::unique_ptr<media::YoutubeAuth> youtubeAuth_;  // before repo_: the repository uses it
#endif
  std::unique_ptr<media::LibraryRepository> repo_;
#if MANATEE_YOUTUBE
  std::unique_ptr<media::Lounge> lounge_;  // none with --offline
  media::lounge::Cast cast_;
  bool castAllowed_ = true;     // youtube.cast
  int castLinkPages_ = 0;       // Link with TV code pages open
#endif
  int castVolume_ = 100;
  bool castMuted_ = false;
  uint64_t castVersion_ = 1;
  std::unique_ptr<media::JellyfinRemote> jfRemote_;  // none with --offline
  media::jfremote::Queue jfQueue_;
  bool jfCastAllowed_ = true;  // jellyfin.cast
  // Tracks a Play asked for, set once the item's file is open.
  struct {
    std::string itemId;
    int audio = media::jfremote::kUnset, subtitle = media::jfremote::kUnset;
  } jfTracks_;
  std::unique_ptr<media::Mpris> mpris_;  // none without AppOptions::mediaKeys
  std::string openedName_;  // of the file or address given on the command line
  std::unique_ptr<media::AirplayReceiver> airplay_;  // none with --offline
  media::airplay::Session airplaySession_;
  bool airplayAllowed_ = false;  // airplay.on
  bool airplayViewing_ = false;  // the player shows the phone's picture
  bool airplayAttached_ = false; // the relay hands the stream to mpv
  double airplayOpenedAt_ = 0;
  net::BlockedTransport* blocked_ = nullptr;  // --offline
  std::unique_ptr<browse::Browser> browser_;
  std::unique_ptr<Surface> browserSurface_;
  bool browserSampled_ = false;
  media::Session session_;
  uint64_t addressesVersion_ = 1;
  // The stream playing now, to move it to the other server address.
  std::string streamUrl_, streamBase_;
  LoadOptions streamLoad_;
  std::string rebaseTo_;          // set when the stream's address went away
  double bufferingSince_ = -1;
  void addressChanged();
  void rebaseStream(const PlayerState& st);
  // Web videos: stream addresses expire (YouTube: after about six hours).
  // A paused or failing stream near that time is resolved again and
  // reopened at the same position.
  void refreshWebStream(const PlayerState& st);
  int64_t webExpires_ = 0;      // Unix seconds, 0: not a web stream
  bool webRefreshing_ = false;
  std::string playErrorId_, playError_;  // the last Play that failed, and why
  bool devSession_ = false;
  std::string sessionPath_, seerrPath_, deviceId_, cacheRoot_, dataRoot_;
  bool devSeerr_ = false;  // the Seerr session came from the development file
  Mode mode_ = Mode::Browse;
  bool quickShown_ = false;  // quick bar while browsing

  // Playback of a library item
  std::unique_ptr<media::PlaybackSession> playback_;
  std::string pendingPlay_;
  bool pendingFromStart_ = false;
  double startingSince_ = 0;
  media::Item nextItem_;
  bool hasNext_ = false;
  bool upNextShown_ = false, upNextDismissed_ = false;
  double endedAt_ = -1;

  ScreenPlacement placement_;
  ScreenPlacement shownPlacement_;  // eases toward placement_
  bool controlsBelow_ = false;       // the picture is too narrow: the controls hang under it
  float controlsTop_ = 0;            // top of the controls, screen-local, meters
  // What Reset screen replaced, while it can still be undone.
  struct ResetUndo {
    double until = -1;
    ScreenPlacement placement;
    ScreenAnchor anchors;
  } resetUndo_;
  static constexpr double kResetUndoS = 6;
  ScreenManipulator manip_;
  int manipPointer_ = -1;
  // Turning: when a press on a ring ended without turning (for the second
  // press of a double press), and on which pointer.
  double rotateTapAt_ = -100;
  int rotateTapPointer_ = -1;
  bool rotateTurned_ = false;
  ScreenGeometry::Handle manipHandle_;  // the handle a resize or turn started from
  std::vector<HapticPulse> haptics_;    // for the next scene
  ui::Smoothed curve_{0, 0.12f};
  ScreenGeometry geom_;
  float aspect_ = 16.f / 9.f;

  // 3D and 180/360 video (video/video_layout.h).
  bool immersive_ = true;     // each eye can see its own picture (SurfaceFactory)
  ResolvedLayout layout_;     // in use
  ResolvedLayout layoutAuto_;  // what it would be with no pick
  std::string layoutName_, layoutScope_, layoutChoice_;  // of the video playing
  std::string frameLayoutSent_;  // what mpv was told
  bool subsInPicture_ = true;
  bool sphereWas_ = false;
  SphereView sphereView_;
  // Overlay mode: the whole frame, of which the left eye's part goes to the
  // screen surface.
  RenderTarget wholeFrame_;

  std::unique_ptr<Surface> screenSurface_;
  bool screenSampled_ = false;
  bool forceVideoRender_ = false;
  bool videoRendered_ = false;
  VideoDraw videoDraw_;
  uint64_t videoDraws_ = 0;
  std::unique_ptr<struct MarkReader> marks_;
  bool videoFrameShown_ = false;  // a frame of the current file reached the screen

  ui::Smoothed controlsFade_{0, 0.11f};
  ui::Smoothed upNextFade_{0, 0.11f};
  ui::Smoothed dockFade_{0, 0.15f};
  ui::Smoothed badgeFade_{0, 0.25f};
  ui::Smoothed noticeFade_{0, 0.15f};
  double noticeUntil_ = -100;
  ui::Smoothed handleFade_{0, 0.2f};
  FocusFade focusFade_;
  ui::Smoothed cornerHot_[4] = {{0, 0.08f}, {0, 0.08f}, {0, 0.08f}, {0, 0.08f}};
  ui::Smoothed ringHot_[4] = {{0, 0.08f}, {0, 0.08f}, {0, 0.08f}, {0, 0.08f}};
  // The grab bar under the screen: under a ray this frame, its hot state,
  // and whether the move going on started from it.
  bool barHovered_ = false, barMoving_ = false;
  ui::Smoothed barHot_{0, 0.08f};
  struct GrabBar {
    float y = 0;           // its centre, screen-local
    float halfLength = 0;  // meters
    float thick = 0;
    float reach = 0;       // hit margin round it
  };
  GrabBar grabBar() const;
  bool onGrabBar(Vec2 local) const;
  bool controlsShown_ = false;
  double lastActivity_ = 0;
  ScreenGeometry::Handle hover_;  // the handle under any ray this frame
  bool screenHovered_ = false;

  PointerCtx pointers_[3];
  // Stick to key repeats
  int stickDir_ = -1;
  double stickNext_ = 0;

  SceneFrame scene_;
  double time_ = 0;
  Pose head_;
  bool quit_ = false;
  bool animating_ = false;
  bool configDirty_ = false;
  double configSaveAt_ = 0;
  PlayerState lastState_;
  int subPosUser_ = 100;     // where the user put subtitles
  int subPosApplied_ = -1;   // what mpv has, lifted while controls show
  double lastWorkMs_ = 0;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  TaskPool work_{1, "mt-app"};  // last: stops before the members it uses go
};

}  // namespace mt
