#include "app/app.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>

#include "browse/cards.h"
#include "browse/screens.h"
#include "core/log.h"
#include "core/paths.h"
#include "gfx/png_writer.h"
#include "ui/style.h"
#include "media/background.h"
#include "media/jellyfin_api.h"
#include "media/media_url.h"
#include "media/tracks.h"
#if MANATEE_YOUTUBE
#include "media/youtube_repository.h"
#endif
#include "scene/side_panel.h"
#include "video/decode_policy.h"
#include "video/mpv_backend.h"

namespace mt {

namespace {

// The store used with no Jellyfin session before any sign-in.
constexpr const char* kLocalStore = "local";

// When a web video's stream addresses stop working. MANATEE_WEB_EXPIRE_S
// pretends they last that many seconds (to test the reopening).
int64_t webStreamExpiry(const std::string& url) {
  int64_t now = int64_t(std::time(nullptr));
  if (const char* e = std::getenv("MANATEE_WEB_EXPIRE_S"); e && std::atoi(e) > 0) return now + std::atoi(e);
  return media::streamExpiry(url, now);
}

// Pixels per degree of view: the player's panels keep their size in view
// whatever the screen's size or distance. The comments panel reads like a
// page and keeps a coarser density, so it comes out larger.
constexpr float kPanelPxPerDegree = 32.0f;
constexpr float kPxPerDegree = 26.0f;
// The controls' bottom edge goes no further below the screen's middle
// than this, seen from the eyes.
constexpr float kControlsLowestDeg = 22.0f;
// Handles at rest: grey and partly clear, as on SteamVR's own panels.
const Color kHandleRest = Color::hex(0xB4B8C0FF);
constexpr float kHandleRestAlpha = 0.6f;
// Overlay shape groups: corner brackets are 0..3.
constexpr int kRingGroup = 10;      // turn arcs, 10..13
constexpr int kGrabBarGroup = 100;  // the grab bar
constexpr int kRayGroup = 200;      // rays, by pointer, kRaySegments each
constexpr int kRaySegments = 5;
constexpr int kCursorGroup = 230;   // cursors, by pointer
constexpr double kControlsTimeout = 4.0;  // seconds without input before hiding
constexpr double kCursorIdle = 1.6;       // cursor and handles fade after this
constexpr float kClickSlopDeg = 1.5f;     // a press that turns further than this is a drag, not a click
constexpr float kStickThreshold = 0.6f;
constexpr double kStickFirstRepeat = 0.38, kStickRepeat = 0.14;
constexpr double kUpNextLead = 30.0;      // seconds before the end the prompt shows
constexpr double kAutoplayDelay = 8.0;    // seconds after the end before the next episode starts
constexpr double kPreviousS = 5.0;        // Previous this close to the start goes to the entry before
constexpr float kWheelStep = 160.0f;      // browser pixels per wheel notch
constexpr float kPlayDim = 0.4f;          // the environment's brightness while a film plays, with dimming on

float smoothK(float dt, float tau) { return 1.0f - std::exp(-dt / tau); }

float angleBetween(Vec3 a, Vec3 b) {
  return degrees(std::acos(clampf(dot(normalize(a), normalize(b)), -1, 1)));
}

double nowMs() {
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

bool scrollAt(ui::Node& n, Vec2 px, Vec2 delta) {
  if (!n.visible || !n.frame.contains(px)) return false;
  for (auto it = n.children.rbegin(); it != n.children.rend(); ++it)
    if (scrollAt(**it, px, delta)) return true;
  return n.scrollBy(delta);
}

}  // namespace

// For the frame log: the test clip's frame number (16 cells along the top,
// bit 0 at the left) and a checksum of two rows. The rows are copied into a
// pixel buffer when the picture is drawn and read a few frames later, so the
// log does not stall the frame; each result goes out as a "D" line.
struct MarkReader {
  struct Slot {
    GLuint pbo = 0;
    GLsync fence = nullptr;
    uint64_t seq = 0;
    int w = 0, cap = 0;
    double ms = 0;  // CLOCK_MONOTONIC when drawn
  };
  Slot slots[8];
  int next = 0;

  ~MarkReader() {
    for (Slot& s : slots) {
      if (s.fence) glDeleteSync(s.fence);
      if (s.pbo) glDeleteBuffers(1, &s.pbo);
    }
  }
  void issue(const RenderTarget& t, uint64_t seq) {
    int w = t.width(), h = t.height();
    if (w < 16 || h < 64) return;
    Slot& s = slots[next];
    next = (next + 1) % 8;
    if (s.fence) resolve(s, true);
    if (!s.pbo) glGenBuffers(1, &s.pbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, s.pbo);
    if (s.cap < w * 8) {
      glBufferData(GL_PIXEL_PACK_BUFFER, w * 8, nullptr, GL_STREAM_READ);
      s.cap = w * 8;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo());
    // mpv draws with FLIP_Y, so the picture's top row is the last GL row.
    glReadPixels(0, h - 1 - h * 20 / 1080, w, 1, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glReadPixels(0, h / 2, w, 1, GL_RGBA, GL_UNSIGNED_BYTE, reinterpret_cast<void*>(intptr_t(w) * 4));
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    s.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    s.seq = seq;
    s.w = w;
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    s.ms = ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
  }
  void poll() {
    for (Slot& s : slots)
      if (s.fence) resolve(s, false);
  }
  void resolve(Slot& s, bool wait) {
    GLenum r = glClientWaitSync(s.fence, wait ? GL_SYNC_FLUSH_COMMANDS_BIT : 0, wait ? 100'000'000 : 0);
    if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED) return;
    glDeleteSync(s.fence);
    s.fence = nullptr;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, s.pbo);
    auto* px = static_cast<const uint8_t*>(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, s.w * 8, GL_MAP_READ_BIT));
    if (px) {
      int64_t code = 0;
      bool clean = true;
      for (int i = 0; i < 16; ++i) {
        int x = (i * 120 + 60) * s.w / 1920;
        int v = px[size_t(x) * 4 + 1];  // green: the warm tint keeps most of it
        if (v > 40 && v < 70) clean = false;  // neither black nor white: no code strip
        if (v >= 70) code |= int64_t(1) << i;
      }
      uint32_t sum = 2166136261u;
      for (int i = 0; i < s.w * 8; ++i) sum = (sum ^ px[i]) * 16777619u;
      frameLog("D %llu code=%lld sum=%08x ms=%.3f", (unsigned long long)s.seq, (long long)(clean ? code : -1), sum,
               s.ms);
      glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  }
};

App::App() = default;
App::~App() { shutdown(); }

bool App::init(const AppOptions& opts, SurfaceFactory* surfaces, void* (*getProc)(const char*),
               std::function<void()> wake) {
  opts_ = opts;
  surfaces_ = surfaces;
  if (!fonts_.init()) return false;
  if (!painter_.init(&fonts_)) return false;

  std::string dir = opts.configDir.empty() ? configDir() : opts.configDir;
  ensureDir(dir);
  configPath_ = dir + "/settings.conf";
  config_.load(configPath_);
  // What finished in the background shows on the Downloads tab during
  // this run only; the next hand over sets a new time.
  backgroundSince_ = std::atoll(config_.getString(media::background::kSinceKey, "0").c_str());
  if (backgroundSince_ > 0) {
    config_.set(media::background::kSinceKey, "0");
    configDirty_ = true;
  }
  placement_.load(config_);
  curve_.snap(placement_.curved ? 1.f : 0.f);
  planeMode_ = config_.getBool("plane.on", false);
  followOn_ = config_.getBool("plane.follow", true);
  rayTilt_.set(config_.getBool("ray.tilt", false));
  rayTilt_.snap();
  pinnedAtStart_ = config_.getBool("screen.pinned", false);
  ui::setAccent(config_.getString("ui.accent", ui::kDefaultAccent));
  stab_.setPlaneMode(planeMode_);
  {
    // Before environments were folders, view.env was void, cinema or
    // passthrough. The cinema room is gone; passthrough is a switch now.
    std::string e = config_.getString("view.env", kVoidEnvironment);
    passthroughOn_ = config_.getBool("view.passthrough", e == "passthrough");
    envId_ = e == "cinema" || e == "passthrough" || e.empty() ? kVoidEnvironment : e;
    envDim_ = config_.getBool("view.envdim", true);
  }
  brightness_ = clampf(config_.getFloat("view.brightness", 1.0f), 0.3f, 1.0f);
  night_ = config_.getBool("view.night", false);
  passthroughAvailable_ = surfaces_->supportsPassthrough();
  dimAvailable_ = surfaces_->supportsBackgroundDim();
  immersive_ = surfaces_->supportsImmersive();
  if (!tintPass_.init()) return false;
  if (!backdropPass_.init()) return false;
  mainQueue_.setWake(wake);

  VideoOptions vo = opts.video;
  if (vo.hwdec.empty()) vo.hwdec = config_.getString("video.hwdec", "");
  if (vo.hwdec.empty()) {
    vo.hwdec = defaultHwdec();
    vo.autoHwdec = true;
  }
  LOGI("hwdec %s%s", vo.hwdec.c_str(), vo.autoHwdec ? " (decode policy on)" : "");
  video_ = std::make_unique<MpvBackend>();
  if (!video_->init(vo, getProc, std::move(wake))) {
    LOGE("video backend failed to start");
    return false;
  }
  video_->setSubtitleScale(config_.getFloat("subs.scale", 1.0f));
  subPosUser_ = std::clamp(config_.getInt("subs.pos", 100), 50, 100);

  PlayerActions a;
  a.togglePause = [this] {
    // A mirrored phone cannot pause: the middle button ends it.
    if (airplayViewing_) {
      mainQueue_.post([this] { stopPlayback(); });
      return;
    }
    const PlayerState& s = video_->state();
    if (s.ended) video_->seek(0, true);
    video_->setPaused(!(s.paused || s.ended) ? true : false);
  };
  a.skip = [this](double d) { video_->seekRelative(d); };
  a.seek = [this](double t, bool final) { video_->seek(t, final); };
  a.selectAudio = [this](int64_t id) {
    video_->setAudioTrack(id);
    rememberTrack(true, id);
  };
  a.selectSubtitle = [this](int64_t id) {
    video_->setSubtitleTrack(id);
    rememberTrack(false, id);
  };
  a.subtitleScale = [this](double d) {
    double v = clampf(float(video_->state().subScale + d), 0.5f, 2.5f);
    video_->setSubtitleScale(v);
    config_.setFloat("subs.scale", float(v));
    configDirty_ = true;
  };
  a.subtitlePosition = [this](int d) {
    subPosUser_ = std::clamp(subPosUser_ + d, 50, 100);
    config_.setInt("subs.pos", subPosUser_);
    configDirty_ = true;
  };
  a.selectLayout = [this](const std::string& id) { setVideoLayout(id); };
  a.toggleCurve = [this] { toggleCurve(); };
  a.playNext = [this] { mainQueue_.post([this] { playNext(); }); };
  a.dismissUpNext = [this] {
    upNextDismissed_ = true;
    showUpNext(false);
  };
  a.togglePassthrough = [this] { setPassthrough(!passthroughOn_); };
  a.openEnvironments = [this] { mainQueue_.post([this] { openEnvironmentPicker(); }); };
  a.selectEnvironment = [this](const std::string& id) { setEnvironment(id); };
  a.brightness = [this](int d) { stepBrightness(d); };
  a.backgroundDim = [this](int d) { stepBackgroundDim(d); };
  a.quit = [this] {
    LOGI("quit from the Quit button (held)");
    requestQuit();
  };
  a.toggleNight = [this] { setNight(!night_); };
  a.togglePlane = [this] { setPlaneMode(!planeMode_); };
  a.togglePlacement = [this] {
    Placement shown = placementMode();
    if (!planeMode_ && shown == Placement::Follow) shown = Placement::Lock;
    Placement next = nextPlacement(shown, planeMode_);
    // Outside plane mode, leaving Pinned keeps the plane mode choice.
    if (!planeMode_ && next == Placement::Lock) next = followOn_ ? Placement::Follow : Placement::Lock;
    setPlacement(next);
  };
  a.resetScreen = [this] { resetOrUndoScreen(); };
  a.back = [this] {
    mainQueue_.post([this] {
      // Overlay mode: the dock shows only with the controls, so its Back
      // in the player goes up a level as B does in the standalone mode
      // (picker, comments, Up Next, then out of playback) but skips
      // hiding the controls.
      if (dimAvailable_ && mode_ == Mode::Play) {
        if (ui_->pickerKind() != PlayerUI::Picker::None)
          ui_->closePicker(focus_, routers());
#if MANATEE_YOUTUBE
        else if (comments_->isOpen())
          closeComments(false);
#endif
        else if (upNextShown_) {
          upNextDismissed_ = true;
          showUpNext(false);
        } else
          stopPlayback();
        return;
      }
      mode_ == Mode::Play ? handleKey(NavKey::Back) : handleBrowseKey(NavKey::Back);
    });
  };
  a.menu = [this] { mainQueue_.post([this] { mode_ == Mode::Play ? handleKey(NavKey::Menu) : handleBrowseKey(NavKey::Menu); }); };
  ui_ = std::make_unique<PlayerUI>(std::move(a));
  ui_->audioButton()->onActivate = [this] {
    ui_->openPicker(PlayerUI::Picker::Audio, video_->state(), focus_, routers(), fonts_);
  };
  ui_->subsButton()->onActivate = [this] {
    ui_->openPicker(PlayerUI::Picker::Subtitles, video_->state(), focus_, routers(), fonts_);
  };
  ui_->layoutButton()->onActivate = [this] {
    ui_->openPicker(PlayerUI::Picker::Layout, video_->state(), focus_, routers(), fonts_);
  };
  ui_->scrub()->previewProvider = [this](double t, ui::Preview& out) { return previewAt(t, out); };

  for (auto& p : pointers_) {
    // A click focuses what it lands on (without scrolling: the ray never
    // moves a list, and without showing focus: the ray's hover is the
    // highlight) and activates it with a press pulse.
    p.router.onClick = [this](ui::Node* n) {
      touchActivity();
      if (n->focusable) focus_.setPointerFocus(n);
      n->trigger();
    };
  }

  auto surface = [&](ui::Panel& p, const char* name) {
    return surfaces_->createSurface(p.width, p.height, false, name);
  };
  // Subtitles and comments first: they lie under the controls.
  if (immersive_)
    subtitlesH_ = panels_.add(&ui_->subtitles, surface(ui_->subtitles, "subtitles"), [this] { return ui_->subtitleBox(); });
#if MANATEE_YOUTUBE
  comments_ = std::make_unique<browse::yt::CommentsPanel>(focus_, [this] { return repo(); });
  comments_->onClose = [this] { closeComments(true); };
  comments_->mayTakeFocus = [this] {
    ui::Node* f = focus_.focused();
    return !f || f == ui_->commentsButton() || comments_->contains(f);
  };
  ui_->commentsButton()->onActivate = [this] { toggleComments(); };
  commentsH_ = panels_.add(&comments_->panel, surface(comments_->panel, "comments"), [this] { return comments_->box(); });
#endif
  controlsH_ = panels_.add(&ui_->controls, surface(ui_->controls, "controls"), [this] { return ui_->controlsBox(); });
  quickH_ = panels_.add(&ui_->quickBar, surface(ui_->quickBar, "quickbar"), [this] { return ui_->quickBox(); });
  pickerH_ = panels_.add(&ui_->picker, surface(ui_->picker, "picker"), [this] { return ui_->pickerBox(); }, true);
  upNextH_ = panels_.add(&ui_->upNext, surface(ui_->upNext, "upnext"), [this] { return ui_->upNextBox(); });
  dockH_ = panels_.add(&ui_->dock, surface(ui_->dock, "dock"), [this] { return ui_->dockBox(); });
  if (dimAvailable_) quitH_ = panels_.add(&ui_->quit, surface(ui_->quit, "quit"), [this] { return ui_->quitBox(); });
  badgeH_ = panels_.add(&ui_->badge, surface(ui_->badge, "badge"), [this] { return ui_->badgeButton(); });
  noticeH_ = panels_.add(&ui_->notice, surface(ui_->notice, "notice"), [this] { return ui_->noticeBox(); });

  // Library: network, caches, session.
  if (opts.offline) {
    auto b = std::make_unique<net::BlockedTransport>();
    blocked_ = b.get();
    transport_ = std::move(b);
  } else {
    transport_ = std::make_unique<net::CurlTransport>();
  }
  images_ = std::make_unique<media::ImageLoader>(transport_.get(), &mainQueue_);
  textures_ = std::make_unique<TextureCache>(images_.get());
  TextureCache::setInstance(textures_.get());
  deviceId_ = media::deviceIdFor(dir + "/device-id");
  sessionPath_ = dir + "/session.json";
  seerrPath_ = dir + "/seerr.json";
  cacheRoot_ = !opts.cacheDir.empty()     ? opts.cacheDir
               : !opts.configDir.empty() ? opts.configDir + "/cache"
                                         : cacheDir();
  dataRoot_ = !opts.configDir.empty() ? opts.configDir + "/data" : dataDir();
  volumeSource_ = std::make_unique<media::SystemVolumes>();
  volumes_ = std::make_unique<media::VolumeList>(volumeSource_.get(), dataRoot_ + "/downloads");
  // Panoramas the user added sit beside the downloads; thumbnails made
  // for them go to the cache.
  // (Absolute: the image loader takes local files by absolute path.)
  {
    std::error_code ec;
    envUserDir_ = std::filesystem::absolute(dataRoot_ + "/environments", ec).string();
    envThumbDir_ = std::filesystem::absolute(cacheRoot_ + "/environment-thumbs", ec).string();
  }
  refreshEnvironments();
  {
    std::error_code ec;
    StillCache::Options so;
    so.dir = std::filesystem::absolute(cacheRoot_ + "/stills", ec).string();
    stills_ = std::make_unique<StillCache>(std::move(so), &mainQueue_);
  }
#if MANATEE_YOUTUBE
  // yt-dlp and Deno live beside the downloads, outside the app bundle, so
  // they can be updated on their own.
  tools_ = std::make_unique<media::MediaTools>(dataRoot_ + "/tools", transport_.get(), !opts.offline);
  tools_->onChange = [this] { mainQueue_.post([] {}); };
  tools_->setCookiesFallback(config_.getBool("youtube.cookies", false));
  tools_->refresh();
  // The YouTube account outlives the library store: it belongs to the app.
  youtubeAuth_ = std::make_unique<media::YoutubeAuth>(dir + "/youtube.json", transport_.get(), !opts.offline);
  youtubeAuth_->onChange = [this] { mainQueue_.post([] {}); };
  youtubeAuth_->loadAccountInfo();
  // A cast target for the phone's YouTube app, while the app runs. Not
  // offline: it lives on YouTube's servers.
  if (!opts.offline) {
    lounge_ = std::make_unique<media::Lounge>(dir + "/lounge.json", transport_.get(), true);
    lounge_->onChange = [this] { mainQueue_.post([] {}); };
    lounge_->onSession = [this] {
      mainQueue_.post([this] {
        cast_.sessionStarted();
        ++castVersion_;
      });
    };
    lounge_->onMessages = [this](std::vector<media::lounge::Message> msgs) {
      mainQueue_.post([this, msgs = std::move(msgs)] { castMessages(msgs); });
    };
    castAllowed_ = config_.getBool("youtube.cast", true);
    updateCastWanted();
  }
#endif
  // A target for the Jellyfin apps' "Play on" list, while the app runs.
  // Not offline: the phone reaches it through the server.
  if (!opts.offline) {
    jfRemote_ = std::make_unique<media::JellyfinRemote>(
        transport_.get(), [] { return net::makeCurlWebSocket(); }, true);
    jfRemote_->onChange = [this] { mainQueue_.post([] {}); };
    jfRemote_->onMessage = [this](const media::jfremote::Message& m) {
      mainQueue_.post([this, m] { jellyfinMessage(m); });
    };
    jfCastAllowed_ = config_.getBool("jellyfin.cast", true);
  }
  // An AirPlay receiver (UxPlay, a separate program), while the app runs.
  // Not offline: the phone reaches it over the network.
  if (!opts.offline) {
    media::AirplayReceiver::Options ao;
    const char* over = std::getenv("MANATEE_UXPLAY");
    const char* path = std::getenv("PATH");
    ao.program = media::airplay::findUxplay(over ? over : "", exeDir(), path ? path : "");
    ao.logDir = logDir();
    ensureDir(cacheRoot_);
    ao.sdpPath = cacheRoot_ + "/airplay.sdp";
    ao.env = media::airplay::bundleEnv(ao.program, cacheRoot_);
    ao.onEvent = [this](const media::airplay::Event& e) { mainQueue_.post([this, e] { airplayEvent(e); }); };
    ao.onChange = [this] { mainQueue_.post([] {}); };
    airplayAllowed_ = config_.getBool("airplay.on", false);
    if (ao.program.empty() && airplayAllowed_) LOGW("airplay: UxPlay not found");
    airplay_ = std::make_unique<media::AirplayReceiver>(std::move(ao));
    airplay_->setWanted(airplayAllowed_);
  }
  // Media keys and headphone buttons. They stay on this machine, so
  // --offline has them too.
  if (opts.mediaKeys) {
    media::Mpris::Options mo = media::Mpris::fromEnvironment();
    mo.onCommand = [this](const media::mpris::Command& c) { mainQueue_.post([this, c] { mediaCommand(c); }); };
    mpris_ = std::make_unique<media::Mpris>(std::move(mo));
  }
  media::Session session;
  if (!opts.devSession.empty()) {
    devSession_ = media::loadDevSession(opts.devSession, session);
    if (!devSession_) LOGW("development session file not usable");
  } else {
    media::loadSession(sessionPath_, session);
  }
  browser_ = std::make_unique<browse::Browser>(this, &focus_);
  ensureBrowserSurface();
  if (session.valid()) {
    openRepository(session);
    browser_->showHome();
  } else {
    // No session: downloads and YouTube still work.
    openLocalRepository();
    showStartPage();
  }

  shownPlacement_ = placement_;
  std::string media = opts.resume.media.empty() ? opts.media : opts.resume.media;
  if (!media.empty()) {
    mode_ = Mode::Play;
    {
      // The same id as from the Files page, so a picked layout holds for both.
      std::error_code ec;
      bool url = media.find("://") != std::string::npos;
      std::string path = url ? media : std::filesystem::absolute(media, ec).lexically_normal().string();
      beginLayout(media::localFileItem(path), path);
      // The last part of an address, without its query: that can hold a token.
      std::string name = media::localFileItem(path).name;
      if (url) {
        name = path.substr(path.find("://") + 3);
        name.resize(std::min(name.size(), name.find_first_of("?#")));
        size_t slash = name.rfind('/');
        name = slash == std::string::npos ? std::string() : name.substr(slash + 1);
      }
      openedName_ = name.empty() ? "Video" : name;
    }
    video_->load(media, opts.resume.valid() ? opts.resume.position : opts.start);
    if (opts.resume.valid()) {
      pauseOnLoad_ = true;
      LOGI("resume at %.1f s", opts.resume.position);
    }
    if (opts.showControlsAtStart || opts.resume.valid()) showControls(true);
    focus_.setFocus(ui_->playButton());
  } else if (!opts.resume.itemId.empty() && repo_) {
    // Open the item again where it was, paused.
    resumeAt_ = opts.resume.position;
    pauseOnLoad_ = true;
    LOGI("resume item at %.1f s", resumeAt_);
    scriptOpen(opts.resume.itemId, true);
  }
  return true;
}

void App::shutdown() {
  if (!video_) return;
  if (playback_) {
    playback_->stop(video_->state().position);
    playback_.reset();
  }
  mpris_.reset();
  if (repo_) repo_->flush(2000);  // let the stop report out
  saveConfig();
  browser_.reset();
  stills_.reset();
#if MANATEE_YOUTUBE
  lounge_.reset();  // tells a connected phone the screen went
#endif
  jfRemote_.reset();
  airplay_.reset();  // stops UxPlay
#if MANATEE_YOUTUBE
  if (comments_) comments_->close();
#endif
  repo_.reset();
#if MANATEE_YOUTUBE
  youtubeAuth_.reset();
  tools_.reset();
#endif
  if (blocked_) LOGI("OFFLINE network requests refused: %d", blocked_->refused());
  textures_.reset();
  images_.reset();
  store_.close();
  stopTrace();
  work_.clear();
  work_.waitIdle(3000);
  pano_.clear();
  video_->shutdown();
  screenSurface_.reset();
  browserSurface_.reset();
  panels_.clear();
#if MANATEE_YOUTUBE
  comments_.reset();
#endif
  marks_.reset();
  video_.reset();
  *alive_ = false;
}

void App::saveConfig() {
  placement_.save(config_);
  config_.setBool("plane.on", planeMode_);
  config_.setBool("plane.follow", followOn_);
  config_.setBool("ray.tilt", rayTilt_.on());
  config_.setBool("screen.pinned", anchors_.pinned());
  config_.set("ui.accent", ui::accentId());
  config_.set("view.env", envId_);
  config_.setBool("view.passthrough", passthroughOn_);
  config_.setBool("view.envdim", envDim_);
  config_.setFloat("view.brightness", brightness_);
  config_.setBool("view.night", night_);
  if (!config_.save(configPath_)) LOGW("could not save %s", configPath_.c_str());
  configDirty_ = false;
}

std::vector<ui::PointerRouter*> App::routers() {
  std::vector<ui::PointerRouter*> r;
  for (auto& p : pointers_) r.push_back(&p.router);
  return r;
}

void App::setScreenWidth(float meters) {
  placement_.width = meters;
  placement_.clampSize();
  configDirty_ = true;
  touchActivity();
}

void App::toggleCurve() {
  if (sphere()) return;
  placement_.curved = !placement_.curved;
  configDirty_ = true;
  touchActivity();
}

void App::recenter(bool fromRuntime) {
  if (sphere()) sphereView_.recenter(head_);
  anchors_.recenter(head_, fromRuntime);
  // The anchor goes to the head, so the screen faces its origin again.
  // A runtime recenter while pinned turns only the room.
  if (!(fromRuntime && anchors_.pinned())) {
    placement_.viewer = {};
    placement_.face();
  }
  touchActivity();
}

void App::resetScreen() {
  if (sphere()) return;
  resetUndo_.placement = placement_;
  resetUndo_.anchors = anchors_;
  resetUndo_.until = time_ + kResetUndoS;
  ScreenPlacement def;
  def.curved = placement_.curved;
  def.face();
  placement_ = def;
  anchors_.recenter(head_);
  ui_->setResetUndo(true);
  configDirty_ = true;
  touchActivity();
  LOGI("screen reset");
}

void App::undoResetScreen() {
  if (!resetUndoable()) return;
  // Where the screen shows now, in the world, before the anchor goes back.
  Pose before = anchors_.anchor();
  anchors_.restore(resetUndo_.anchors);
  Pose after = anchors_.anchor();
  if (manipPointer_ < 0) {
    // A pinned anchor is back at once: start the shown screen where it is
    // now, seen from the restored anchor, so it glides back too.
    Pose rel = after.inverse() * before;
    shownPlacement_.center = rel.transform(shownPlacement_.center);
    shownPlacement_.viewer = rel.transform(shownPlacement_.viewer);
    shownPlacement_.face();
  }
  bool curved = placement_.curved;
  placement_ = resetUndo_.placement;
  placement_.curved = curved;
  resetUndo_.until = -1;
  ui_->setResetUndo(false);
  configDirty_ = true;
  touchActivity();
  LOGI("screen reset undone");
}

void App::placeScreen(Vec3 center, float rollDeg) {
  placement_.center = center;
  placement_.roll = radians(rollDeg);
  placement_.viewer = {};
  placement_.face();
  placement_.clampSize();
  configDirty_ = true;
  touchActivity();
}

void App::printScreen() {
  Vec3 c = geom_.pose.position - head_.position;
  Vec3 f = head_.forward();
  float off = degrees(std::acos(clampf(dot(normalize(c), normalize(f)), -1, 1)));
  std::printf("SCREEN center=%.2f,%.2f,%.2f width=%.2f roll=%.0f curved=%d distance=%.2f off=%.1f undo=%d\n",
              placement_.center.x, placement_.center.y, placement_.center.z, placement_.width,
              degrees(placement_.roll), int(placement_.curved), length(c), off, int(resetUndoable()));
  std::fflush(stdout);
}

void App::showControls(bool show) {
  if (show) touchActivity();
  if (show == controlsShown_) return;
  controlsShown_ = show;
  if (!show) {
    ui_->closePicker(focus_, routers());
    // With the controls gone, Accept should take the Up Next prompt.
    if (upNextShown_ && mode_ == Mode::Play) focus_.setFocus(ui_->upNextPlay());
  } else if (mode_ == Mode::Play && (!focus_.focused() || !focus_.reachable(focus_.focused()) ||
                                     (upNextShown_ && focus_.focused() == ui_->upNextPlay()))) {
    focus_.setFocus(ui_->playButton());
  }
}

bool App::wantsText() const { return mode_ == Mode::Browse && browser_ && browser_->wantsText(); }

bool App::idle() const {
  return !animating_ && mainQueue_.empty() && (!textures_ || !textures_->busy()) &&
         (!stills_ || !stills_->busy()) && (!repo_ || !repo_->busy());
}

// ---------------------------------------------------------------- comfort

void App::setPlaneMode(bool on) {
  if (on == planeMode_) return;
  planeMode_ = on;
  stab_.setPlaneMode(on);
  anchors_.yawFollow().reset();
  configDirty_ = true;
  ++prefsVersion_;
  touchActivity();
  LOGI("plane mode %s", on ? "on" : "off");
}

void App::setRayTilt(bool on) {
  if (on == rayTilt_.on()) return;
  rayTilt_.set(on);
  configDirty_ = true;
  ++prefsVersion_;
  touchActivity();
  showNotice(on ? "Ray tilt on" : "Ray tilt off");
  LOGI("ray tilt %s", on ? "on" : "off");
}

void App::showNotice(const std::string& text) {
  ui_->setNotice(text);
  noticeUntil_ = time_ + 1.6;
  mainQueue_.post([] {});  // wakes an idle desktop loop to draw it
}

void App::setFollow(bool on) { setPlacement(on ? Placement::Follow : Placement::Lock); }

Placement App::placementMode() const {
  if (anchors_.pinned()) return Placement::Pinned;
  return followOn_ ? Placement::Follow : Placement::Lock;
}

void App::setPlacement(Placement p) {
  if (p == placementMode()) return;
  // Follow and Lock are remembered apart from Pinned, so leaving Pinned
  // returns to the one chosen before.
  if (p != Placement::Pinned) followOn_ = p == Placement::Follow;
  // The saved anchor was in the other mode: no undo across a mode change.
  if (resetUndoable()) {
    resetUndo_.until = -1;
    ui_->setResetUndo(false);
  }
  Pose before = anchors_.anchor();
  anchors_.setMode(p == Placement::Pinned ? Placement::Pinned : followOn_ ? Placement::Follow : Placement::Lock, head_);
  // Leaving Pinned levels the anchor: the same screen, seen from it.
  Pose rel = anchors_.anchor().inverse() * before;
  for (ScreenPlacement* sp : {&placement_, &shownPlacement_}) {
    sp->center = rel.transform(sp->center);
    sp->viewer = rel.transform(sp->viewer);
    sp->face();
  }
  configDirty_ = true;
  ++prefsVersion_;
  touchActivity();
  LOGI("placement %s", placementName(p));
}

// ---------------------------------------------------------------- environments

void App::refreshEnvironments() {
  envs_ = listEnvironments(assetPath("environments"), envUserDir_);
  ++envVersion_;
  // A folder without thumb.jpg gets one made once, in the cache, named by
  // the panorama's size and time so a new picture gets a new one.
  for (auto& e : envs_) {
    if (e.isVoid() || !e.thumb.empty()) continue;
    std::error_code ec;
    auto size = std::filesystem::file_size(e.panorama, ec);
    auto time = std::filesystem::last_write_time(e.panorama, ec).time_since_epoch().count();
    std::string thumb = envThumbDir_ + "/" + e.id + "-" + std::to_string(size) + "-" + std::to_string(time) + ".jpg";
    if (std::filesystem::exists(thumb, ec)) {
      e.thumb = thumb;
      continue;
    }
    std::weak_ptr<bool> alive = alive_;
    work_.post([this, alive, id = e.id, pano = e.panorama, thumb] {
      if (!makeEnvironmentThumb(pano, thumb)) return;
      mainQueue_.post([this, alive, id, thumb] {
        auto a = alive.lock();
        if (!a || !*a) return;
        for (auto& x : envs_)
          if (x.id == id) x.thumb = thumb;
        ++envVersion_;
      });
    });
  }
}

void App::openEnvironmentPicker() {
  refreshEnvironments();
  if (!quickShown_ && mode_ != Mode::Play) setQuickBar(true);
  if (mode_ == Mode::Play) showControls(true);
  std::vector<PlayerUI::EnvChoice> list;
  for (auto& e : envs_) {
    PlayerUI::EnvChoice c;
    c.id = e.id;
    c.name = e.name;
    if (!e.thumb.empty()) c.thumb = {"env:" + e.thumb, e.thumb, {}};
    list.push_back(std::move(c));
  }
  ui_->setEnvironments(std::move(list), envId_);
  ui_->openPicker(PlayerUI::Picker::Environment, video_->state(), focus_, routers(), fonts_);
  updateFocusScopes();
  touchActivity();
}

void App::setEnvironment(const std::string& id) {
  const EnvironmentInfo& e = findEnvironment(envs_, id);
  if (e.id == envId_) return;
  envId_ = e.id;
  configDirty_ = true;
  ++prefsVersion_;
  touchActivity();
  LOGI("environment %s", e.isVoid() ? "void" : e.bundled ? e.id.c_str() : "of the user's");
  std::vector<PlayerUI::EnvChoice> list;
  for (auto& x : envs_) list.push_back({x.id, x.name, x.thumb.empty() ? media::ImageRequest{} : media::ImageRequest{"env:" + x.thumb, x.thumb, {}}});
  ui_->setEnvironments(std::move(list), envId_);
}

void App::setPassthrough(bool on) {
  if (on && !passthroughAvailable_) return;
  if (on == passthroughOn_) return;
  passthroughOn_ = on;
  configDirty_ = true;
  ++prefsVersion_;
  touchActivity();
  LOGI("passthrough %s", on ? "on" : "off");
}

void App::setEnvironmentDim(bool on) {
  if (on == envDim_) return;
  envDim_ = on;
  configDirty_ = true;
  ++prefsVersion_;
}

bool App::stepEnvironment(float dt) {
  bool moving = false;
  // Overlay mode shows no environment (the background dim stands in for it); the
  // choice stays saved for the OpenXR mode.
  static const std::string kVoid = kVoidEnvironment;
  const EnvironmentInfo& want = findEnvironment(envs_, dimAvailable_ ? kVoid : envId_);
  if (want.id != envShownId_) {
    // Fade the old one out, then swap.
    envFade_.set(0);
    if (envFade_.value < 0.01f || !pano_.texture()) {
      envShownId_ = want.id;
      if (want.isVoid())
        pano_.clear();
      else
        pano_.load(want.panorama);
    }
    moving = true;
  }
  moving |= pano_.step();
  if (want.id == envShownId_) {
    if (pano_.failed() && !want.isVoid()) {
      showNotice("Could not load " + want.name);
      envId_ = envShownId_ = kVoidEnvironment;
      pano_.clear();
      ++prefsVersion_;
    }
    envFade_.set(pano_.texture() ? 1.f : 0.f);
  }
  moving |= envFade_.step(dt);
  return moving;
}

void App::setAccent(const std::string& id) {
  ui::setAccent(id);
  if (ui::accentId() != id) LOGW("unknown accent, using %s", ui::accentId().c_str());
  ui_->themeChanged();
  markSurfacesDirty();
  configDirty_ = true;
  ++prefsVersion_;
  touchActivity();
  mainQueue_.post([] {});  // wakes an idle desktop loop to draw it
}

App::Prefs App::prefs() const {
  Prefs p;
  p.accent = ui::accentId();
  p.placement = placementMode();
  p.plane = planeMode_;
  p.rayTilt = rayTilt_.on();
  p.environment = envId_;
  for (auto& e : envs_) p.environments.push_back({e.id, e.name});
  p.passthrough = passthroughOn_;
  p.passthroughAvailable = passthroughAvailable_;
  p.environmentDim = envDim_;
  media::background::Settings bg = media::background::loadSettings(config_);
  p.backgroundDownloads = bg.enabled;
  p.finishOnCharger = bg.charger;
#if MANATEE_YOUTUBE
  p.youtubeCookies = tools_ && tools_->cookiesFallback();
#endif
  return p;
}

#if MANATEE_YOUTUBE
void App::setYoutubeCookies(bool on) {
  if (!tools_ || tools_->cookiesFallback() == on) return;
  tools_->setCookiesFallback(on);
  config_.setBool("youtube.cookies", on);
  configDirty_ = true;
  ++prefsVersion_;
  LOGI("youtube: Firefox cookies for blocked videos %s", on ? "on" : "off");
}

// ---------------------------------------------------------------- casting

void App::updateCastWanted() {
  if (!lounge_) return;
  // Before a phone linked, only while the code is on show.
  lounge_->setWanted(castLinkPages_ > 0 || (castAllowed_ && lounge_->linked()));
}

void App::setCasting(bool on) {
  if (castAllowed_ == on) return;
  castAllowed_ = on;
  config_.setBool("youtube.cast", on);
  configDirty_ = true;
  ++castVersion_;
  LOGI("cast: casting from phones %s", on ? "allowed" : "off");
  updateCastWanted();
}

void App::forgetPhones() {
  if (!lounge_) return;
  lounge_->forget();
  cast_.sessionStarted();
  ++castVersion_;
  updateCastWanted();
}

void App::castLinkOpen(bool open) {
  castLinkPages_ = std::max(0, castLinkPages_ + (open ? 1 : -1));
  updateCastWanted();
}

App::CastStatus App::castStatus() const {
  CastStatus c;
  if (!lounge_) return c;
  c.available = true;
  c.allowed = castAllowed_;
  c.linked = lounge_->linked();
  c.bound = lounge_->bound();
  c.error = lounge_->error();
  if (c.bound)
    for (auto& r : cast_.remotes()) c.phones.push_back(r.name.empty() ? "a phone" : r.name);
  return c;
}

media::lounge::PlayerView App::castView() const {
  media::lounge::PlayerView v;
  v.volume = castVolume_;
  v.muted = castMuted_;
  std::string yt = youtubePlaying();
  if (!yt.empty() && (mode_ == Mode::Play || mode_ == Mode::Starting)) {
    const PlayerState& st = video_->state();
    v.videoId = yt;
    v.loading = !st.loaded || st.duration <= 0;
    v.paused = st.paused || pauseOnLoad_;
    v.ended = st.ended;
    v.position = st.position;
    v.duration = st.duration;
  } else if (mode_ == Mode::Starting && media::isYoutubeId(pendingPlay_)) {
    v.videoId = media::youtubeIdOf(pendingPlay_);
    v.loading = true;
  }
  return v;
}

void App::castMessages(const std::vector<media::lounge::Message>& msgs) {
  if (!lounge_) return;
  size_t phones = cast_.remotes().size();
  for (const auto& m : msgs) {
    if (m.name == "setPlaylist" || m.name == "setVideo") {
      std::string ids = m.arg("videoIds"), at = m.arg("currentTime");
      size_t n = ids.empty() ? 1 : size_t(std::count(ids.begin(), ids.end(), ',')) + 1;
      LOGI("cast: %s %s at %s s (%zu in the list)", m.name.c_str(), m.arg("videoId").c_str(),
           at.empty() ? "0" : at.c_str(), n);
    } else if (m.name == "seekTo")
      LOGI("cast: seekTo %s s", m.arg("newTime").c_str());
    else if (m.name == "setVolume")
      LOGI("cast: setVolume %s%s", m.arg("volume").c_str(), m.arg("muted") == "true" ? " muted" : "");
    else if (m.name != "loungeStatus" && m.name != "getNowPlaying" && m.name != "getVolume")
      LOGI("cast: %s", m.name.c_str());
    std::vector<media::lounge::Action> acts;
    std::vector<media::lounge::Out> out;
    cast_.handle(m, castView(), acts, out);
    for (const auto& a : acts) castAct(a);
    lounge_->send(std::move(out));
  }
  size_t now = cast_.remotes().size();
  if (now != phones) {
    if (now > phones) LOGI("cast: phone connected (%zu now)", now);
    else LOGI("cast: phone disconnected (%zu left)%s", now, playback_ ? ", playback goes on" : "");
    ++castVersion_;
  }
  if (now > 0 && !lounge_->linked()) {
    // Linking a phone means casting is wanted.
    lounge_->markLinked();
    if (!castAllowed_) setCasting(true);
    updateCastWanted();
  }
}

void App::castAct(const media::lounge::Action& a) {
  using A = media::lounge::Action;
  bool loaded = playback_ && (mode_ == Mode::Play || mode_ == Mode::Starting);
  switch (a.kind) {
    case A::Load: castOpen(a.videoId, a.time); break;
    case A::Play:
      if (!loaded || lifecycle_ == Lifecycle::Hidden) break;  // nobody to watch it
      if (video_->state().ended) video_->seek(0, true);
      pauseOnLoad_ = false;
      video_->setPaused(false);
      break;
    case A::Pause:
      if (!loaded) break;
      if (!video_->state().loaded) pauseOnLoad_ = true;
      video_->setPaused(true);
      break;
    case A::Seek:
      if (loaded) video_->seek(a.time, true);
      break;
    case A::Volume: setVolume(a.volume, a.muted); break;
    case A::Stop:
      if (mode_ != Mode::Browse) stopPlayback();
      break;
  }
  touchActivity();
}

void App::castOpen(const std::string& videoId, double at) {
  if (!repo_ || videoId.empty()) return;
  if (youtubePlaying() == videoId && playback_ && mode_ == Mode::Play && !video_->state().ended) {
    if (at > 0) video_->seek(at, true);
    return;
  }
  if (mode_ != Mode::Browse) stopPlayback();
  media::Item it;
  it.id = "yt:" + videoId;
  it.kind = media::ItemKind::Video;
  it.webUrl = media::youtubeWatchUrl(videoId);
  LOGI("cast: opening %s at %.0f s", videoId.c_str(), at);
  resumeAt_ = at > 0 ? at : -1;
  play(it, at <= 0);
  // Asleep: open it, but wait for the user.
  if (lifecycle_ == Lifecycle::Hidden) pauseOnLoad_ = true;
}

#endif  // MANATEE_YOUTUBE

void App::castTick() {
  if (jfRemote_)
    jfRemote_->setWanted(jfCastAllowed_ && repo_ && repo_->signedIn() && !repo_->offline());
  jellyfinTracks();
#if MANATEE_YOUTUBE
  if (!lounge_) return;
  updateCastWanted();
  if (!lounge_->bound() || cast_.remotes().empty()) return;
  std::vector<media::lounge::Out> out;
  cast_.tick(castView(), time_, out);
  lounge_->send(std::move(out));
#endif
}

#if MANATEE_YOUTUBE
std::string App::scriptCastLine() const {
  CastStatus c = castStatus();
  media::lounge::PlayerView v = castView();
  std::string q;
  for (auto& id : cast_.queue()) q += (q.empty() ? "" : ",") + id;
  char buf[512];
  std::snprintf(buf, sizeof buf,
                "CAST available=%d allowed=%d linked=%d bound=%d phones=%zu video=%s state=%d pos=%.1f queue=%s "
                "index=%d volume=%d error=%s",
                int(c.available), int(c.allowed), int(c.linked), int(c.bound), c.phones.size(),
                v.videoId.empty() ? "-" : v.videoId.c_str(), media::lounge::stateCode(v), v.position,
                q.empty() ? "-" : q.c_str(), cast_.index(), castVolume_, c.error.empty() ? "-" : c.error.c_str());
  return buf;
}
#endif

// ---------------------------------------------------------------- Jellyfin cast

App::JellyfinCast App::jellyfinCast() const {
  JellyfinCast c;
  c.allowed = jfCastAllowed_;
  if (!jfRemote_) return c;
  c.available = true;
  c.signedIn = repo_ && repo_->signedIn();
  c.connected = jfRemote_->connected();
  c.error = jfRemote_->error();
  return c;
}

void App::setJellyfinCasting(bool on) {
  if (jfCastAllowed_ == on) return;
  jfCastAllowed_ = on;
  config_.setBool("jellyfin.cast", on);
  configDirty_ = true;
  ++castVersion_;
  LOGI("jellyfin cast: casting from Jellyfin apps %s", on ? "allowed" : "off");
  castTick();
}

bool App::jellyfinFollows() const { return playback_ && jfQueue_.follows(playback_->playable().item.id); }

void App::setVolume(int volume, bool muted) {
  castVolume_ = std::clamp(volume, 0, 100);
  castMuted_ = muted;
  video_->setVolume(castMuted_ ? 0 : castVolume_);
  if (playback_) playback_->reportSoon();
}

std::vector<media::jfremote::TrackRef> App::trackRefs(bool audio) const {
  std::vector<media::jfremote::TrackRef> out;
  for (const Track& t : video_->state().tracks)
    if (t.type == (audio ? "audio" : "sub")) out.push_back({t.id, t.external});
  return out;
}

media::PlayerReport App::jellyfinReport(const media::Playable& p) const {
  media::PlayerReport r;
  r.valid = true;
  r.volume = castVolume_;
  r.muted = castMuted_;
  const media::MediaSource* src = nullptr;
  for (auto& m : p.item.sources)
    if (!src || m.id == p.mediaSourceId) src = &m;
  if (src && video_) {
    int64_t aid = 0, sid = 0;
    for (const Track& t : video_->state().tracks) {
      if (t.selected && t.type == "audio") aid = t.id;
      if (t.selected && t.type == "sub") sid = t.id;
    }
    r.audioStream = media::jfremote::jellyfinStream(*src, aid, true, trackRefs(true));
    r.subtitleStream = media::jfremote::jellyfinStream(*src, sid, false, trackRefs(false));
  }
  // The stop report of an entry comes after the queue moved on: found by
  // its item.
  if (int at = jfQueue_.find(p.item.id); at >= 0) {
    std::vector<std::string> ids = jfQueue_.items();
    for (int i = 0; i < int(ids.size()); ++i) r.queue.push_back({ids[size_t(i)], jfQueue_.playlistItemId(i)});
    r.playlistItemId = jfQueue_.playlistItemId(at);
  } else {
    // Started in the headset: a queue of one.
    r.queue.push_back({p.item.id, "playlistItemLocal"});
    r.playlistItemId = "playlistItemLocal";
  }
  return r;
}

void App::jellyfinMessage(const media::jfremote::Message& m) {
  using M = media::jfremote::Message;
  LOGI("jellyfin cast: %s", media::jfremote::describe(m).c_str());
  if (!repo_) return;
  switch (m.kind) {
    case M::Play: {
      // Something started in the headset joins the queue first, so
      // PlayNext and PlayLast add after it.
      if (playback_ && mode_ == Mode::Play && !jellyfinFollows() && !media::isWebId(playback_->playable().item.id)) {
        media::jfremote::PlayRequest own;
        own.itemIds = {playback_->playable().item.id};
        jfQueue_.apply(own, false);
      }
      bool playing = jellyfinFollows() && mode_ != Mode::Browse;
      if (jfQueue_.apply(m.play, playing)) {
        jellyfinOpen(m.play.startTicks, m.play.mediaSourceId, m.play.audioIndex, m.play.subtitleIndex);
      } else {
        LOGI("jellyfin cast: queued, %d in the list", jfQueue_.size());
        showNotice(m.play.itemIds.size() == 1 ? "Added to the queue" : "Added to the queue (" +
                                                                         std::to_string(m.play.itemIds.size()) + ")");
        if (playback_) playback_->reportSoon();
      }
      break;
    }
    case M::Playstate: jellyfinPlaystate(m); break;
    case M::General: jellyfinGeneral(m); break;
    default: break;
  }
}

void App::jellyfinOpen(int64_t startTicks, const std::string& sourceId, int audio, int subtitle) {
  std::string id = jfQueue_.current();
  if (id.empty() || !repo_) return;
  if (mode_ != Mode::Browse) stopPlayback();
  setQuickBar(false);
  jfTracks_.itemId = id;
  jfTracks_.audio = audio;
  jfTracks_.subtitle = subtitle;
  LOGI("jellyfin cast: opening %d of %d%s", jfQueue_.index() + 1, jfQueue_.size(),
       startTicks > 0 ? (" at " + std::to_string(int(media::jf::ticksToSeconds(startTicks))) + " s").c_str() : "");
  auto done = std::make_shared<bool>(false);
  std::weak_ptr<bool> alive = alive_;
  repo_->item(id, [this, alive, done, id, startTicks, sourceId](const media::Result<media::Item>& r) {
    if (!alive.lock() || *done) return;
    if (!r.ok) {
      if (!r.final) return;
      *done = true;
      LOGW("jellyfin cast: could not open the item (%s)", r.error.c_str());
      showNotice("Could not open what the phone sent");
      return;
    }
    *done = true;
    if (jfQueue_.current() != id) return;  // the phone sent something newer
    media::Item it = r.value;
    it.playSourceId = sourceId;
    if (!media::isPlayable(it)) {
      LOGW("jellyfin cast: not something to play here");
      showNotice("Manatee cannot play this");
      return;
    }
    if (mode_ != Mode::Browse) stopPlayback();
    resumeAt_ = startTicks > 0 ? media::jf::ticksToSeconds(startTicks) : -1;
    play(it, startTicks <= 0);
    // Asleep: open it, but wait for the user.
    if (lifecycle_ == Lifecycle::Hidden) pauseOnLoad_ = true;
  });
  touchActivity();
}

// Called every frame: the tracks a Play asked for, once the file is open
// (after the player's own choice).
void App::jellyfinTracks() {
  if (jfTracks_.itemId.empty() || !playback_ || mode_ != Mode::Play) return;
  if (playback_->playable().item.id != jfTracks_.itemId) return;
  const PlayerState& st = video_->state();
  if (!st.loaded || st.tracks.empty()) return;
  if (jfTracks_.audio != media::jfremote::kUnset) jellyfinSetTrack(true, jfTracks_.audio, false);
  if (jfTracks_.subtitle != media::jfremote::kUnset) jellyfinSetTrack(false, jfTracks_.subtitle, false);
  jfTracks_ = {};
}

void App::jellyfinSetTrack(bool audio, int streamIndex, bool remember) {
  if (!playback_ || mode_ != Mode::Play) return;
  const media::Playable& p = playback_->playable();
  const media::MediaSource* src = nullptr;
  for (auto& m : p.item.sources)
    if (!src || m.id == p.mediaSourceId) src = &m;
  if (!src) return;
  int64_t id = media::jfremote::playerTrack(*src, streamIndex, audio, trackRefs(audio));
  if (id < 0) {
    LOGW("jellyfin cast: no %s track for stream %d", audio ? "audio" : "subtitle", streamIndex);
    return;
  }
  LOGI("jellyfin cast: %s stream %d is track %lld", audio ? "audio" : "subtitle", streamIndex, (long long)id);
  if (audio)
    video_->setAudioTrack(id);
  else
    video_->setSubtitleTrack(id);
  if (remember) rememberTrack(audio, id);
  playback_->reportSoon();
}

void App::jellyfinPlaystate(const media::jfremote::Message& m) {
  const std::string& c = m.command;
  bool loaded = playback_ && (mode_ == Mode::Play || mode_ == Mode::Starting);
  if (c == "Stop") {
    if (mode_ != Mode::Browse) stopPlayback();
    jfQueue_.clear();
  } else if (c == "Pause") {
    if (loaded) remotePause();
  } else if (c == "Unpause") {
    if (loaded) remotePlay();
  } else if (c == "PlayPause") {
    if (loaded) remotePlayPause();
  } else if (c == "Seek") {
    if (loaded && m.seekTicks >= 0) remoteSeek(media::jf::ticksToSeconds(m.seekTicks));
  } else if (c == "Rewind") {
    if (loaded) remoteSeekBy(-10);
  } else if (c == "FastForward") {
    if (loaded) remoteSeekBy(30);
  } else if (c == "NextTrack") {
    if (loaded) remoteNext();
  } else if (c == "PreviousTrack") {
    if (loaded) remotePrevious();
  } else {
    LOGI("jellyfin cast: %s is not handled", c.c_str());
    return;
  }
  if (playback_) playback_->reportSoon();
  touchActivity();
}

void App::jellyfinGeneral(const media::jfremote::Message& m) {
  const std::string& c = m.command;
  auto number = [&](const char* k, int def) {
    std::string v = m.arg(k);
    char* end = nullptr;
    long n = std::strtol(v.c_str(), &end, 10);
    return v.empty() || !end || *end ? def : int(n);
  };
  auto key = [&](NavKey k) {
    // The headset asleep takes no steps.
    if (lifecycle_ == Lifecycle::Hidden) return;
    touchActivity();
    if (mode_ == Mode::Play)
      handleKey(k);
    else
      handleBrowseKey(k);
  };
  if (c == "SetVolume") {
    setVolume(number("Volume", castVolume_), castMuted_);
  } else if (c == "VolumeUp" || c == "VolumeDown") {
    setVolume(castVolume_ + (c == "VolumeUp" ? 5 : -5), castMuted_);
  } else if (c == "Mute" || c == "Unmute" || c == "ToggleMute") {
    setVolume(castVolume_, c == "Mute" ? true : c == "Unmute" ? false : !castMuted_);
  } else if (c == "SetAudioStreamIndex") {
    jellyfinSetTrack(true, number("Index", -1), true);
  } else if (c == "SetSubtitleStreamIndex") {
    jellyfinSetTrack(false, number("Index", -1), true);
  } else if (c == "DisplayMessage") {
    std::string head = m.arg("Header"), text = m.arg("Text");
    std::string line = head.empty() ? text : text.empty() ? head : head + "  \xC2\xB7  " + text;
    if (line.empty()) return;
    showNotice(line);
    int ms = number("TimeoutMs", 4000);
    noticeUntil_ = time_ + std::clamp(ms / 1000.0, 1.6, 15.0);
  } else if (c == "GoHome") {
    if (lifecycle_ == Lifecycle::Hidden) return;
    if (mode_ != Mode::Browse) stopPlayback();
    setQuickBar(false);
    browser_->showHome();
  } else if (c == "Back") {
    key(NavKey::Back);
  } else if (c == "Select") {
    key(NavKey::Accept);
  } else if (c == "MoveUp" || c == "MoveDown" || c == "MoveLeft" || c == "MoveRight") {
    key(c == "MoveUp" ? NavKey::Up : c == "MoveDown" ? NavKey::Down : c == "MoveLeft" ? NavKey::Left : NavKey::Right);
  } else {
    LOGI("jellyfin cast: %s is not handled", c.c_str());
  }
}

std::string App::scriptJellyfinCastLine() const {
  JellyfinCast c = jellyfinCast();
  std::string q;
  for (auto& id : jfQueue_.items()) q += (q.empty() ? "" : ",") + id;
  std::string item = playback_ ? playback_->playable().item.id : std::string();
  const PlayerState& st = video_->state();
  media::PlayerReport r = playback_ ? jellyfinReport(playback_->playable()) : media::PlayerReport{};
  const char* state = mode_ == Mode::Starting                  ? "loading"
                      : mode_ != Mode::Play || !playback_      ? "none"
                      : !st.loaded                             ? "loading"
                      : st.paused || pauseOnLoad_ || st.ended ? "paused"
                                                               : "playing";
  char buf[768];
  std::snprintf(buf, sizeof buf,
                "JFCAST available=%d allowed=%d connected=%d item=%s state=%s pos=%.1f queue=%s index=%d "
                "volume=%d muted=%d audio=%d sub=%d error=%s",
                int(c.available), int(c.allowed), int(c.connected), item.empty() ? "-" : item.c_str(), state,
                st.position, q.empty() ? "-" : q.c_str(), jfQueue_.index(), castVolume_, int(castMuted_),
                r.audioStream, r.subtitleStream, c.error.empty() ? "-" : c.error.c_str());
  return buf;
}

bool App::scriptJellyfinCastIs(const std::string& want) const {
  if (want == "connected") return jfRemote_ && jfRemote_->connected();
  if (want == "disconnected") return !jfRemote_ || !jfRemote_->connected();
  std::string line = scriptJellyfinCastLine();
  return line.find(" state=" + want + " ") != std::string::npos;
}

// ---------------------------------------------------------------- remotes

void App::remotePause() {
  if (!video_->state().loaded) pauseOnLoad_ = true;
  video_->setPaused(true);
}

void App::remotePlay() {
  if (lifecycle_ == Lifecycle::Hidden) return;  // nobody to watch it
  if (video_->state().ended) video_->seek(0, true);
  pauseOnLoad_ = false;
  video_->setPaused(false);
}

void App::remotePlayPause() {
  const PlayerState& st = video_->state();
  if (st.paused || pauseOnLoad_ || st.ended)
    remotePlay();
  else
    remotePause();
}

void App::remoteSeek(double seconds) { video_->seek(seconds, true); }

void App::remoteSeekBy(double seconds) { video_->seekRelative(seconds); }

bool App::remoteHasNext() const {
  return (jellyfinFollows() && jfQueue_.hasNext()) || (hasNext_ && mode_ == Mode::Play);
}

void App::remoteNext() {
  if (jellyfinFollows() && jfQueue_.next())
    jellyfinOpen(-1, {}, media::jfremote::kUnset, media::jfremote::kUnset);
  else if (hasNext_ && mode_ == Mode::Play)
    playNext();
}

void App::remotePrevious() {
  // Near the start: the entry before; else back to the start.
  if (jellyfinFollows() && video_->state().position < kPreviousS && jfQueue_.previous())
    jellyfinOpen(-1, {}, media::jfremote::kUnset, media::jfremote::kUnset);
  else
    video_->seek(0, true);
}

// ---------------------------------------------------------------- media buttons

bool App::castHas(int step) const {
#if MANATEE_YOUTUBE
  std::string yt = youtubePlaying();
  int at = cast_.index(), size = int(cast_.queue().size());
  return lounge_ && !yt.empty() && at >= 0 && at < size && cast_.queue()[size_t(at)] == yt && at + step >= 0 &&
         at + step < size;
#else
  return false;
#endif
}

void App::castStep(int step) {
#if MANATEE_YOUTUBE
  // As if the phone had pressed it, so the phone hears of it too.
  media::lounge::Message m;
  m.name = step > 0 ? "next" : "previous";
  castMessages({m});
#endif
}

// A mirrored phone (AirPlay) does not count: it cannot pause.
bool App::mediaLoaded() const {
  return !airplayViewing_ && (mode_ == Mode::Play || (mode_ == Mode::Starting && playback_));
}

void App::mediaCommand(const media::mpris::Command& c) {
  using C = media::mpris::Command;
  if (c.kind == C::Volume) {
    setVolume(int(std::lround(c.value * 100)), false);
    return;
  }
  if (!mediaLoaded()) return;
  // Asleep: it is paused and stays so.
  if (lifecycle_ == Lifecycle::Hidden && c.kind != C::Pause && c.kind != C::Stop) return;
  const PlayerState& st = video_->state();
  bool seekable = st.loaded && st.duration > 0;
  switch (c.kind) {
    case C::Play: remotePlay(); break;
    case C::PlayPause: remotePlayPause(); break;
    // Some headphones send Stop when taken off or switched off. A pause
    // keeps the video and its place.
    case C::Pause:
    case C::Stop: remotePause(); break;
    case C::Next:
      if (castHas(1)) castStep(1);
      else remoteNext();
      break;
    case C::Previous:
      if (castHas(-1) && st.position < kPreviousS) castStep(-1);
      else remotePrevious();
      break;
    case C::Seek:
      if (seekable) remoteSeekBy(c.value);
      break;
    case C::SetPosition:
      if (seekable) remoteSeek(c.value);
      break;
    case C::Volume: break;
  }
  if (playback_) playback_->reportSoon();
  touchActivity();
}

// Called every frame, and when the app hides, as no frame may follow that.
void App::pushMediaState() {
  if (!mpris_) return;
  using media::mpris::Status;
  media::mpris::State s;
  s.volume = castMuted_ ? 0 : castVolume_ / 100.0;
  const PlayerState& st = video_->state();
  if (airplayViewing_ && mode_ == Mode::Play) {
    // Playing, with nothing a button could do. The phone's name stays here.
    s.status = Status::Playing;
    s.key = "airplay";
    s.title = "AirPlay";
    s.position = -1;
  } else if (mediaLoaded()) {
    bool hidden = lifecycle_ == Lifecycle::Hidden;
    s.status = hidden || st.paused || pauseOnLoad_ || st.ended ? Status::Paused : Status::Playing;
    if (playback_) {
      const media::Item& it = playback_->playable().item;
      s.key = it.id;
      s.title = it.name;
      s.artist = !it.seriesName.empty() ? it.seriesName : it.channel;
      s.length = it.runtime;
    } else {
      s.key = s.title = openedName_;
    }
    if (st.duration > 0) s.length = st.duration;
    s.position = st.loaded ? st.position : -1;
    s.canPlay = !hidden;
    s.canPause = true;
    s.canSeek = !hidden && st.loaded && st.duration > 0;
    s.canNext = !hidden && (remoteHasNext() || castHas(1));
    s.canPrevious = !hidden;
  }
  mpris_->setState(std::move(s));
}

// ---------------------------------------------------------------- AirPlay

App::AirplayStatus App::airplayStatus() const {
  AirplayStatus a;
  a.available = airplay_ != nullptr;
  a.allowed = airplayAllowed_;
  if (!airplay_) return a;
  media::AirplayReceiver::Status st = airplay_->status();
  a.installed = st.installed;
  a.running = st.running;
  a.error = st.error;
  a.mirroring = airplaySession_.mirroring();
  return a;
}

void App::setAirplay(bool on) {
  if (airplayAllowed_ == on) return;
  airplayAllowed_ = on;
  config_.setBool("airplay.on", on);
  configDirty_ = true;
  ++castVersion_;
  LOGI("airplay: %s", on ? "on" : "off");
  if (!on && airplayViewing_) stopPlayback();
  if (airplay_) airplay_->setWanted(on);
}

void App::airplayEvent(const media::airplay::Event& e) {
  using media::airplay::Kind;
  switch (e.kind) {
    case Kind::Version:
      if (e.text == media::airplay::kUxplayVersion)
        LOGI("airplay: UxPlay %s", e.text.c_str());
      else
        LOGW("airplay: UxPlay %s (Manatee is tested with %s)", e.text.c_str(), media::airplay::kUxplayVersion);
      break;
    case Kind::Ready: LOGI("airplay: ready"); break;
    case Kind::Client: LOGI("airplay: a device asks to connect (%s)", e.model.c_str()); break;
    case Kind::MirrorStart: LOGI("airplay: mirroring started"); break;
    case Kind::Picture: LOGI("airplay: the first picture reached UxPlay"); break;
    case Kind::MirrorStop: LOGI("airplay: mirroring stopped"); break;
    case Kind::Lost: LOGI("airplay: the device went quiet"); break;
    case Kind::Failed: LOGW("airplay: UxPlay: %s", e.text.c_str()); break;
    default: break;
  }
  media::airplay::Session::Do d = airplaySession_.event(e);
  ++castVersion_;
  if (d == media::airplay::Session::Do::Open) {
    airplayOpen();
  } else if (d == media::airplay::Session::Do::Close && airplayViewing_) {
    LOGI("airplay: back to the page before");
    stopPlayback();
  }
}

void App::airplayOpen() {
  if (!airplay_) return;
  if (airplayViewing_) {
    // Another device took over (UxPlay runs with -nohold); its stream
    // starts with a key picture, so the player carries on.
    showNotice(airplaySession_.connectedNotice());
    return;
  }
  if (lifecycle_ == Lifecycle::Hidden) {
    LOGI("airplay: nobody is watching, dropping the device");
    airplaySession_.dropped();
    airplay_->drop();
    return;
  }
  if (mode_ != Mode::Browse) stopPlayback();
  setQuickBar(false);
  playErrorId_.clear();
  playError_.clear();
  mode_ = Mode::Starting;
  startingSince_ = time_;
  browser_->setLoading(true);
  browser_->setBlackout(0.92f);
  airplayViewing_ = true;
  airplayAttached_ = false;
  airplayOpenedAt_ = time_;
  videoFrameShown_ = false;
  streamUrl_.clear();
  webExpires_ = 0;
  rebaseTo_.clear();
  beginLayout({}, {});
  LoadOptions lo;
  lo.live = true;
  video_->load(airplay_->sdpPath(), 0, lo);
  std::string label = airplaySession_.phone().empty() ? "AirPlay" : airplaySession_.phone();
  ui_->setLive(true, label);
  ui_->setCommentsAvailable(false);
  closeComments(false);
  hasNext_ = false;
  showUpNext(false);
  showNotice(airplaySession_.connectedNotice());
  ++castVersion_;
  LOGI("airplay: opening the player on the mirrored screen");
}

std::string App::scriptAirplayLine() const {
  AirplayStatus a = airplayStatus();
  std::string line = "AIRPLAY available=" + std::to_string(a.available) + " on=" + std::to_string(a.allowed) +
                     " installed=" + std::to_string(a.installed) + " running=" + std::to_string(a.running) +
                     " phase=" + media::airplay::phaseName(airplaySession_.phase()) +
                     " viewing=" + std::to_string(airplayViewing_) + " playing=" + std::to_string(mode_ == Mode::Play);
  if (airplay_) {
    media::AirplayRelay::Stats r = airplay_->relay().stats();
    line += " video=" + std::to_string(r.videoPackets) + " audio=" + std::to_string(r.audioPackets) +
            " sent=" + std::to_string(r.sent) + " attached=" + std::to_string(r.attached);
  }
  const PlayerState& st = video_->state();
  if (airplayViewing_) line += " size=" + std::to_string(st.videoWidth) + "x" + std::to_string(st.videoHeight);
  if (!a.error.empty()) line += " error=\"" + a.error + "\"";
  return line;
}

bool App::scriptAirplayIs(const std::string& want) const {
  AirplayStatus a = airplayStatus();
  if (want == "off") return !a.allowed;
  if (want == "running") return a.running;
  if (want == "stopped") return !a.running;
  if (want == "ready") return a.running && airplaySession_.phase() == media::airplay::Session::Phase::Ready;
  if (want == "mirroring") return airplaySession_.mirroring();
  if (want == "viewing") return airplayViewing_ && mode_ == Mode::Play;
  return false;
}

void App::setBackgroundDownloads(bool on) {
  media::background::Settings bg = media::background::loadSettings(config_);
  if (bg.enabled == on) return;
  bg.enabled = on;
  media::background::saveSettings(config_, bg);
  configDirty_ = true;
  ++prefsVersion_;
  LOGI("background downloads %s", on ? "on" : "off");
}

void App::setFinishOnCharger(bool on) {
  media::background::Settings bg = media::background::loadSettings(config_);
  if (bg.charger == on) return;
  bg.charger = on;
  media::background::saveSettings(config_, bg);
  configDirty_ = true;
  ++prefsVersion_;
  LOGI("finish on the charger %s", on ? "on" : "off");
}

int64_t App::backgroundSince() const { return backgroundSince_; }

void App::backgroundSeen() { backgroundSince_ = 0; }

void App::stepBrightness(int steps) {
  float b = clampf(std::round((brightness_ + steps * 0.1f) * 10) / 10, 0.3f, 1.0f);
  if (b == brightness_) return;
  brightness_ = b;
  configDirty_ = true;
  markSurfacesDirty();
  touchActivity();
}

void App::stepBackgroundDim(int steps) {
  if (!dimAvailable_) return;
  float v = clampf(std::round((backgroundDim_ + steps * 0.25f) * 4) / 4, 0.f, 1.f);
  if (v == backgroundDim_) return;
  backgroundDim_ = v;
  touchActivity();
}

void App::setNight(bool on) {
  if (on == night_) return;
  night_ = on;
  configDirty_ = true;
  markSurfacesDirty();
  touchActivity();
}

// The quick bar while browsing takes focus, so stick users land on it, and
// gives it back to the page when it closes.
void App::setQuickBar(bool show) {
  if (show == quickShown_) return;
  quickShown_ = show;
  touchActivity();
  if (show) {
    ui::Node* f = focus_.focused();
    for (ui::Node* n = f; n; n = n->parent)
      if (n == &browser_->panel.root && browser_->top()) browser_->top()->savedFocus = f;
    quickH_->focusable = true;
    updateFocusScopes();
    focus_.setFocus(ui_->quickFirst());
  } else {
    if (ui_->pickerKind() == PlayerUI::Picker::Environment) ui_->closePicker(focus_, routers());
    focus_.forgetWithin(&ui_->quickBar.root);
    browser_->restoreFocus();
  }
}

Vec3 App::tint() const {
  // Night keeps red, trims green and more blue (linear light).
  Vec3 t = night_ ? Vec3{1.0f, 0.80f, 0.58f} : Vec3{1, 1, 1};
  return t * brightness_;
}

void App::markSurfacesDirty() {
  forceVideoRender_ = true;
  if (browser_) browser_->panel.root.dirty = true;
  for (auto& h : panels_.all()) h->panel->root.dirty = true;
}

void App::setDisplayRate(double hz) {
  if (video_) video_->setDisplayFps(hz);
}

void App::setDisplayTiming(int64_t displayNs, int64_t periodNs) {
  if (video_) video_->setDisplayTiming(displayNs, periodNs);
}

void App::setLifecycle(Lifecycle l) {
  if (l == lifecycle_) return;
  LOGI("lifecycle %s", l == Lifecycle::Focused ? "focused" : l == Lifecycle::Visible ? "visible" : "hidden");
  Lifecycle was = lifecycle_;
  lifecycle_ = l;
  // A live picture cannot wait for the headset: stop and let the phone go.
  if (l == Lifecycle::Hidden && airplayViewing_) stopPlayback();
  if (l == Lifecycle::Hidden && video_) {
    // Asleep: pause and save the position now; the loop may not run again
    // for a long time.
    const PlayerState& st = video_->state();
    if (st.loaded && !st.paused) video_->setPaused(true);
    if (playback_) playback_->update(time_, st.loaded, st.position, st.duration, true, st.ended);
    if (configDirty_) saveConfig();
  }
  if (was == Lifecycle::Hidden && mode_ == Mode::Play) showControls(true);  // awake, paused, controls up
#if MANATEE_YOUTUBE
  if (lounge_) lounge_->setHidden(l == Lifecycle::Hidden);
#endif
  if (jfRemote_) jfRemote_->setHidden(l == Lifecycle::Hidden);
  if (airplay_) airplay_->setHidden(l == Lifecycle::Hidden);
  for (auto& p : pointers_) p.router.cancel();
  pushMediaState();
}

ResumeState App::suspend() {
  ResumeState r;
  setLifecycle(Lifecycle::Hidden);
  if (mode_ == Mode::Play || mode_ == Mode::Starting) {
    double pos = video_->state().position;
    if (playback_) {
      r.itemId = playback_->playable().item.id;
      r.position = pos;
    } else if (!opts_.media.empty()) {
      r.media = opts_.media;
      r.position = pos;
    }
  }
  return r;
}

void App::printView() {
  std::printf("VIEW env=%s shown=%.2f passthrough=%.2f lights=%.2f brightness=%.1f night=%d plane=%d follow=%d placement=%s "
              "follows=%d fallback=%d trusted=%d jumps=%d tilt=%d lifecycle=%d paused=%d roll=%.0f handle=%d%s\n",
              envId_.c_str(), pano_.texture() ? envFade_.value : 0.f, passthrough_.value, ambient_.value,
              brightness_, int(night_), int(planeMode_), int(followOn_),
              placementName(placementMode()), anchors_.follows(),
              int(stab_.fallback()), int(stab_.positionTrusted()), stab_.rejectedJumps(),
              int(rayTilt_.on()), int(lifecycle_), int(video_->state().paused), degrees(placement_.roll),
              hover_.corner, hover_.corner >= 0 ? (hover_.rotate ? ":turn" : ":resize") : "");
  std::fflush(stdout);
}

bool App::startTrace(const std::string& path) {
  stopTrace();
  trace_ = std::fopen(path.c_str(), "w");
  if (!trace_) return false;
  std::fprintf(trace_,
               "t,raw_x,raw_y,raw_z,raw_yaw,pos_valid,pos_tracked,head_x,head_y,head_z,head_yaw,off_x,off_y,off_z,"
               "screen_eye_x,screen_eye_y,screen_eye_z,anchor_yaw,plane,fallback\n");
  return true;
}

void App::stopTrace() {
  if (trace_) std::fclose(trace_);
  trace_ = nullptr;
}

void App::writeTrace(const InputFrame& in) {
  if (!trace_) return;
  // Where the screen center is relative to the head the runtime draws from.
  const Pose& rt = stab_.runtimeHead();
  Vec3 eye = rt.inverseTransform(geom_.pose.position + offset_);
  auto yawDeg = [](const Quat& q) { return degrees(yawOf(q.rotate({0, 0, -1}))); };
  std::fprintf(trace_, "%.4f,%.4f,%.4f,%.4f,%.2f,%d,%d,%.4f,%.4f,%.4f,%.2f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.2f,%d,%d\n",
               time_, in.head.position.x, in.head.position.y, in.head.position.z, yawDeg(in.head.orientation),
               int(in.headPositionValid), int(in.headPositionTracked), head_.position.x, head_.position.y,
               head_.position.z, yawDeg(head_.orientation), offset_.x, offset_.y, offset_.z, eye.x, eye.y, eye.z,
               yawDeg(anchors_.anchor().orientation), int(planeMode_), int(stab_.fallback()));
}

void App::updateTracking(const InputFrame& in, float dt) {
  TrackedPose tp;
  tp.pose = in.head;
  tp.orientationValid = in.headOrientationValid;
  tp.positionValid = in.headPositionValid;
  tp.orientationTracked = in.headOrientationTracked;
  tp.positionTracked = in.headPositionTracked;
  bool fallbackWas = stab_.fallback();
  stab_.update(tp, dt);
  head_ = stab_.head();
  offset_ = stab_.offset();
  if (stab_.fallback() != fallbackWas)
    LOGI("position tracking %s at %.1f s", stab_.fallback() ? "lost: orientation only" : "back", uptimeMs() / 1000.0);
}

// ---------------------------------------------------------------- library

void App::openLocalRepository() {
  // The last library used, for its downloads; else a store of its own.
  std::string lastKey = config_.getString("library.key");
  openRepository({}, lastKey.empty() ? std::string(kLocalStore) : lastKey);
}

void App::showStartPage() {
  if (repo_ && repo_->hasLibraryDownloads()) {
    browser_->showHome();
#if MANATEE_YOUTUBE
  } else if (repo_ && repo_->youtube() && repo_->youtube()->used()) {
    browser_->reset(browse::makeYoutubeScreen(*browser_));
#endif
  } else if (!config_.getBool("welcome.seen", false)) {
    // First run: nothing configured and nothing used yet.
    browser_->showWelcome();
  } else {
    browser_->showHome();
  }
}

void App::welcomeSeen() {
  if (config_.getBool("welcome.seen", false)) return;
  config_.setBool("welcome.seen", true);
  configDirty_ = true;
}

std::vector<media::LocalPlace> App::localPlaces() const {
  const char* home = std::getenv("HOME");
  return media::localPlaces(home ? home : "", volumeSource_ ? volumeSource_->mounts() : std::string(),
                            volumes_ ? volumes_->removablePrefixes : std::vector<std::string>{});
}

std::string App::pickedLayout(const std::string& path) const {
  return repo_ ? repo_->trackPrefs(media::fileScope(media::localFileItem(path))).layout : std::string();
}

void App::playFile(const std::string& path) {
  if (!repo_ || mode_ != Mode::Browse) return;
  media::Playable p;
  p.item = media::localFileItem(path);
  p.url = path;
  p.local = true;
  pendingPlay_ = p.item.id;
  pendingFromStart_ = false;
  mode_ = Mode::Starting;
  startingSince_ = time_;
  quickShown_ = false;
  browser_->setLoading(true);
  browser_->setBlackout(0.92f);
  playErrorId_.clear();
  playError_.clear();
  LOGI("play a local file");
  // Next frame, as a library item would start.
  mainQueue_.post([this, p] {
    if (pendingPlay_ != p.item.id || mode_ != Mode::Starting) return;
    startPlayback(p);
  });
}

void App::openRepository(const media::Session& s, const std::string& key) {
  repo_.reset();
  store_.close();
  session_ = s;
  std::string k = s.valid() ? s.cacheKey() : key;
  std::string dir = cacheRoot_ + "/" + k;
  // The first sign-in takes over what was kept before it (YouTube
  // downloads, played videos): the store moves to the library's name.
  // Download folders keep their place; rows store them in full.
  if (s.valid() && config_.getString("library.key").empty()) {
    std::error_code ec;
    std::string local = cacheRoot_ + "/" + kLocalStore;
    if (std::filesystem::exists(local, ec) && !std::filesystem::exists(dir, ec)) {
      std::filesystem::rename(local, dir, ec);
      LOGI("library: the local store moves to the signed-in library%s", ec ? " (failed)" : "");
    }
  }
  ensureDir(dir);
  store_.open(dir + "/meta.db");
  images_->setDiskDir(dir + "/images");
  media::LibraryRepository::Options o;
  o.session = s;
  o.networkAllowed = !opts_.offline;
#if MANATEE_YOUTUBE
  o.tools = tools_.get();
  o.youtubeAuth = youtubeAuth_.get();
#endif
  o.artDir = dir + "/offline-art";
  o.folderPrefix = k;
  o.volume = config_.getString("downloads.volume", media::VolumeList::kInternal);
  o.prefs.language = config_.getString("subs.lang");
  o.prefs.mode = config_.getString("subs.mode");
  // Seerr: the development file's session if it has one, else the saved
  // one if it belongs to this Jellyfin user.
  devSeerr_ = false;
  if (s.valid()) {
    media::SeerrSession seerr;
    if (devSession_ && media::loadDevSeerr(opts_.devSession, seerr)) {
      devSeerr_ = true;
      o.seerr = seerr;
    } else if (media::loadSeerrSession(seerrPath_, seerr) &&
               (seerr.jellyfinUserId.empty() || seerr.jellyfinUserId == s.userId)) {
      o.seerr = seerr;
    }
  }
  repo_ = std::make_unique<media::LibraryRepository>(o, &store_, transport_.get(), &mainQueue_, volumes_.get());
  repo_->onPrefs = [this](const media::SubtitlePrefs& p) {
    if (config_.getString("subs.lang") == p.language && config_.getString("subs.mode") == p.mode) return;
    config_.set("subs.lang", p.language);
    config_.set("subs.mode", p.mode);
    configDirty_ = true;
  };
  repo_->onVolumeChange = [this](const std::string& id) {
    config_.set("downloads.volume", id);
    configDirty_ = true;
  };
  repo_->onModeChange = [this] { repositoryModeChanged(); };
  repo_->playerReport = [this](const media::Playable& p) { return jellyfinReport(p); };
  if (jfRemote_) jfRemote_->setTarget(s, repo_->jellyfinBase());
  repo_->onAddressChange = [this] { addressChanged(); };
  repo_->onSeerrSession = [this](const media::SeerrSession* fresh) {
    if (devSeerr_) return;  // the development file is never written
    if (fresh) {
      if (!media::saveSeerrSession(seerrPath_, *fresh)) LOGW("could not save the Seerr session");
    } else {
      LOGW("seerr: signed out; link again from Requests");
      media::removeSession(seerrPath_);
    }
  };
  if (s.valid() && config_.getString("library.key") != k) {
    config_.set("library.key", k);
    configDirty_ = true;
  }
  repo_->start();
}

void App::repositoryModeChanged() {
  // A session that expired with nothing downloaded: back to sign-in.
  if (repo_ && !repo_->signedIn() && !repo_->hasDownloads() && !repo_->offline()) {
    LOGW("signed out by the server");
    browser_->showHome();
    browser_->push(browse::makeSignInScreen(*browser_));
  }
}

void App::signedIn(const media::Session& s) {
  // The sign-in screen runs this from its own callback: finish next frame.
  mainQueue_.post([this, s0 = s] {
    media::Session s = s0;
    if (s.storeKey.empty()) s.storeKey = media::chooseStoreKey(s, cacheRoot_);
    if (!media::saveSession(sessionPath_, s)) LOGW("could not save the session");
    devSession_ = false;
    openRepository(s);
    browser_->showHome();
    // One step more, seen and accepted once: link Seerr with this session.
    if (repo_ && !repo_->requestsLinked()) browser_->openLinkSeerr();
  });
}

void App::seerrLinked(const media::SeerrSession& s) {
  mainQueue_.post([this, s] {
    if (!repo_) return;
    if (!devSeerr_ && !media::saveSeerrSession(seerrPath_, s)) LOGW("could not save the Seerr session");
    LOGI("SEERR linked (%s)", s.apiKey.empty() ? "session" : "API key");
    repo_->setSeerr(&s);
    browser_->back();
  });
}

// ---------------------------------------------------------------- addresses

void App::addressChanged() {
  ++addressesVersion_;
  if (!repo_ || streamUrl_.empty()) return;
  auto a = repo_->jellyfinAddresses();
  // The stream's address went away: move it to the one in use when mpv
  // runs short (rebaseStream). Moving home again needs nothing: the main
  // address still works.
  if (!a.local.empty() && streamBase_ == a.local && !a.onLocal) rebaseTo_ = a.main;
}

// Moves a stream from an address that stopped answering to the one in use,
// at the same position, once mpv is short of data (its cache covers a
// while). A stream from the local address that stalls tells the keeper.
void App::rebaseStream(const PlayerState& st) {
  if (streamUrl_.empty() || !playback_ || !repo_) return;
  if (st.buffering) {
    if (bufferingSince_ < 0) bufferingSince_ = time_;
    auto a = repo_->jellyfinAddresses();
    if (time_ - bufferingSince_ > 3 && rebaseTo_.empty() && streamBase_ == a.local)
      repo_->streamStalled(streamBase_);
  } else {
    bufferingSince_ = -1;
  }
  if (rebaseTo_.empty() || !st.loaded) return;
  bool short_ = st.buffering || !st.error.empty() || (st.cachedUntil > 0 && st.cachedUntil - st.position < 8);
  if (!short_) return;
  std::string from = streamBase_;
  streamUrl_ = media::rebase(streamUrl_, from, rebaseTo_);
  for (auto& sub : streamLoad_.subtitles) sub.url = media::rebase(sub.url, from, rebaseTo_);
  streamBase_ = rebaseTo_;
  rebaseTo_.clear();
  bool paused = st.paused;
  LOGI("stream moves to the other server address at %.1f s", st.position);
  video_->load(streamUrl_, st.position, streamLoad_);
  if (paused) pauseOnLoad_ = true;
}

void App::refreshWebStream(const PlayerState& st) {
  if (webExpires_ <= 0 || webRefreshing_ || !playback_ || !repo_ || mode_ != Mode::Play || !st.loaded) return;
  int64_t now = int64_t(std::time(nullptr));
  // Ten minutes ahead of time while paused; at once when the stream fails
  // after the time.
  bool due = now > webExpires_ - 600;
  bool failing = !st.error.empty() || (st.buffering && bufferingSince_ >= 0 && time_ - bufferingSince_ > 5);
  if (!due || !(st.paused || failing)) return;
  webRefreshing_ = true;
  media::Item item = playback_->playable().item;
  double at = st.position;
  bool paused = st.paused;
  LOGI("web stream: addresses expire, resolving again at %.1f s", at);
  repo_->forgetResolve(item.id);
  repo_->playable(item, [this, id = item.id, at, paused](const media::Result<media::Playable>& r) {
    if (!playback_ || playback_->playable().item.id != id || mode_ != Mode::Play) return;
    if (!r.ok) {
      LOGW("web stream: could not resolve again (%s)", r.error.c_str());
      webRefreshing_ = false;
      webExpires_ = int64_t(std::time(nullptr)) + 120;  // try again in a while
      return;
    }
    streamLoad_.headers = r.value.headers;
    streamLoad_.audioFile = r.value.audioUrl;
    streamUrl_ = r.value.url;
    video_->load(streamUrl_, at, streamLoad_);
    if (paused) pauseOnLoad_ = true;
    webExpires_ = webStreamExpiry(streamUrl_);
    webRefreshing_ = false;
    LOGI("web stream: opened again at %.1f s%s", at, paused ? ", paused" : "");
  });
}

browse::BrowserHost::Addresses App::addresses() const {
  Addresses out;
  if (!repo_) return out;
  auto j = repo_->jellyfinAddresses();
  out.jellyfin = j.main;
  out.jellyfinLocal = j.local;
  out.jellyfinOnLocal = j.onLocal;
  auto s = repo_->seerrAddresses();
  out.seerr = s.main;
  out.seerrLocal = s.local;
  out.seerrOnLocal = s.onLocal;
  out.seerrLinked = !s.main.empty();
  out.online = !repo_->offline();
  out.serverId = repo_->serverId();
  return out;
}

void App::setAddresses(const Addresses& want, std::function<void(const std::string&)> done) {
  if (!repo_ || !session_.valid()) {
    if (done) done("Not signed in");
    return;
  }
  Addresses now = addresses();
  Addresses a = want;
  a.jellyfin = media::normalizeServerUrl(a.jellyfin);
  a.jellyfinLocal = media::normalizeServerUrl(a.jellyfinLocal);
  a.seerr = media::normalizeServerUrl(a.seerr);
  a.seerrLocal = media::normalizeServerUrl(a.seerrLocal);
  if (a.jellyfin.empty()) {
    if (done) done("Enter a server address");
    return;
  }
  media::SeerrSession seerr;
  bool haveSeerr = now.seerrLinked && media::loadSeerrSession(seerrPath_, seerr);
  std::string expected = now.serverId.empty() ? session_.serverId : now.serverId;
  net::Transport* t = transport_.get();
  std::weak_ptr<bool> alive = alive_;
  // A new main address gets the token, so it must prove itself first;
  // local ones are only used once they do (see server_address.h).
  work_.post([this, alive, t, a, now, expected, seerr, haveSeerr, done] {
    std::string error;
    if (a.jellyfin != now.jellyfin) {
      media::ServerIdentity id = media::jellyfinIdentity(*t, a.jellyfin, 4000);
      if (!id.answered) error = "Server not reachable";
      else if (!media::sameServer(expected, id)) error = "Not the same server";
    }
    std::string fingerprint = seerr.fingerprint;
    if (error.empty() && haveSeerr && !a.seerr.empty() && a.seerr != now.seerr) {
      if (fingerprint.empty()) fingerprint = media::seerrIdentity(*t, now.seerr, 4000).id;
      media::ServerIdentity id = media::seerrIdentity(*t, a.seerr, 4000);
      if (!id.answered) error = "Seerr not reachable";
      else if (!media::sameServer(fingerprint, id)) error = "Not the same Seerr";
    }
    mainQueue_.post([this, alive, a, now, seerr, haveSeerr, fingerprint, error, done] {
      if (!alive.lock()) return;
      if (!error.empty() || !repo_) {
        if (done) done(error.empty() ? "Not signed in" : error);
        return;
      }
      media::Session s = session_;
      s.serverUrl = a.jellyfin;
      s.localUrl = a.jellyfinLocal;
      if (s.storeKey.empty()) s.storeKey = s.cacheKey();  // keep the store when the address changes
      if (!devSession_ && !media::saveSession(sessionPath_, s)) LOGW("could not save the session");
      media::SeerrSession sr = seerr;
      if (haveSeerr) {
        if (!a.seerr.empty()) sr.url = a.seerr;
        sr.localUrl = a.seerrLocal;
        sr.fingerprint = fingerprint;
        if (!devSeerr_ && !media::saveSeerrSession(seerrPath_, sr)) LOGW("could not save the Seerr session");
      }
      bool mainChanged = s.serverUrl != now.jellyfin || (haveSeerr && sr.url != now.seerr);
      if (mainChanged) {
        LOGI("server: main address changed");
        openRepository(s);
      } else {
        session_ = s;
        repo_->setLocalAddresses(s.localUrl, haveSeerr ? sr.localUrl : std::string());
      }
      ++addressesVersion_;
      if (done) done("");
    });
  });
}

std::vector<std::string> App::seerrAddresses() const {
  std::vector<std::string> out;
  if (devSession_) {
    std::string dev = media::devSeerrUrl(opts_.devSession);
    if (!dev.empty()) out.push_back(dev);
  }
  media::SeerrSession saved;
  if (media::loadSeerrSession(seerrPath_, saved)) out.push_back(saved.url);
  for (auto& u : media::guessSeerrUrls(session_.serverUrl)) out.push_back(u);
  return out;
}

void App::signOut() {
  mainQueue_.post([this] {
    if (!devSession_) {
      media::removeSession(sessionPath_);
      media::removeSession(seerrPath_);  // it belongs to that Jellyfin user
    }
    repo_.reset();
    store_.close();
    session_ = {};
    textures_->clear();
    // Downloads, files and YouTube stay usable; back from sign-in goes home.
    openLocalRepository();
    browser_->showHome();
    browser_->push(browse::makeSignInScreen(*browser_));
  });
}

void App::signIn() {
  mainQueue_.post([this] { browser_->push(browse::makeSignInScreen(*browser_)); });
}

void App::scriptDownload(const std::string& id) {
  if (!repo_) return;
  auto finished = std::make_shared<bool>(false);
  repo_->item(id, [this, finished](const media::Result<media::Item>& r) {
    if (*finished || !r.ok) return;
    if (!r.final && !repo_->canDownload()) return;  // wait for the fresh copy
    *finished = true;
    LOGI("script: download %s", r.value.id.c_str());
    repo_->download(r.value);
  });
}

bool App::downloadsIdle() const {
  if (!repo_) return true;
  for (auto& e : repo_->downloadEntries())
    if (e.state == media::DownloadState::Queued || e.state == media::DownloadState::Downloading) return false;
  return true;
}

void App::scriptUrl(const std::string& url, bool download) {
  if (!repo_) return;
  repo_->lookupUrl(url, [this, download](const media::Result<media::Item>& r) {
    std::printf("URL ok=%d id=%s title=%s error=%s\n", int(r.ok), r.ok ? r.value.id.c_str() : "-",
                r.ok ? r.value.name.c_str() : "-", r.error.empty() ? "-" : r.error.c_str());
    std::fflush(stdout);
    if (!r.ok || !repo_) return;
    if (download)
      repo_->download(r.value);
    else
      play(r.value, false);
  });
}

void App::play(const media::Item& item, bool fromStart) {
  if (!repo_ || mode_ != Mode::Browse || !media::isPlayable(item)) return;
  pendingPlay_ = item.id;
  pendingFromStart_ = fromStart;
  mode_ = Mode::Starting;
  startingSince_ = time_;
  quickShown_ = false;
  browser_->setLoading(true);
  browser_->setBlackout(0.92f);
  std::string id = item.id;
  playErrorId_.clear();
  playError_.clear();
  repo_->playable(item, [this, id](const media::Result<media::Playable>& r) {
    if (pendingPlay_ != id || mode_ != Mode::Starting) return;
    if (!r.ok) {
      LOGW("cannot play: %s", r.error.c_str());
      playErrorId_ = id;
      playError_ = r.error.empty() ? "Could not play this" : r.error;
      stopPlayback();
      return;
    }
    media::Playable p = r.value;
    if (pendingFromStart_) p.startPosition = 0;
    if (resumeAt_ >= 0) {
      p.startPosition = resumeAt_;
      resumeAt_ = -1;
    }
    startPlayback(std::move(p));
  });
}

void App::playFrom(const media::Item& item, double seconds) {
  play(item, seconds <= 0);
  // The start position goes in once the stream is known (see play).
  if (mode_ == Mode::Starting && pendingPlay_ == item.id && seconds > 0) resumeAt_ = seconds;
}

bool App::saveScreen(const std::string& path) {
  Surface* s = mode_ == Mode::Play ? screenSurface_.get() : browserSurface_.get();
  if (!s || !s->sampleTexture()) return false;
  const RenderTarget& t = s->begin();
  int w = t.width(), h = t.height();
  std::vector<uint8_t> px(size_t(w) * h * 4), flipped(px.size());
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo());
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  s->end();
  for (int y = 0; y < h; ++y)
    std::copy_n(&px[size_t(h - 1 - y) * w * 4], size_t(w) * 4, &flipped[size_t(y) * w * 4]);
  for (size_t i = 3; i < flipped.size(); i += 4) flipped[i] = 255;
  bool ok = writePng(path, w, h, flipped);
  if (ok) LOGI("screen shot %s", path.c_str());
  return ok;
}

void App::scriptOpen(const std::string& id, bool playIt) {
  if (!repo_) return;
#if MANATEE_YOUTUBE
  if (!playIt && (media::isYoutubeId(id) || media::isYoutubeChannelId(id))) {
    media::Item it;
    it.id = id;
    it.kind = media::isYoutubeId(id) ? media::ItemKind::Video : media::ItemKind::Channel;
    if (it.kind == media::ItemKind::Channel) it.channelId = id.substr(4);
    else it.webUrl = media::youtubeWatchUrl(media::youtubeIdOf(id));
    browser_->openItem(it);
    return;
  }
#endif
  auto finished = std::make_shared<bool>(false);
  repo_->item(id, [this, playIt, finished](const media::Result<media::Item>& r) {
    if (*finished || !r.ok) return;
    // The first answer (cached or fresh) is enough.
    *finished = true;
    if (playIt)
      play(r.value, false);
    else
      browser_->openItem(r.value);
  });
}

void App::scriptPickTrack(bool audio, int64_t id) {
  if (mode_ != Mode::Play) return;
  if (audio)
    video_->setAudioTrack(id);
  else
    video_->setSubtitleTrack(id);
  rememberTrack(audio, id);
}

void App::scriptOpenPicker(const std::string& kind) {
  if (mode_ != Mode::Play) return;
  showControls(true);
  ui_->openPicker(kind == "audio"    ? PlayerUI::Picker::Audio
                  : kind == "layout" ? PlayerUI::Picker::Layout
                                     : PlayerUI::Picker::Subtitles,
                  video_->state(), focus_, routers(), fonts_);
}

// ---------------------------------------------------------------- 3D and 180/360

void App::beginLayout(const media::Item& item, const std::string& path) {
  layoutScope_ = media::fileScope(item);
  layoutChoice_ = repo_ && !layoutScope_.empty() ? repo_->trackPrefs(layoutScope_).layout : std::string();
  // The file's name, else the title. Not for YouTube: its 360 degree videos
  // are cube maps, so a title that says 360 would show them wrong.
  layoutName_.clear();
  if (!media::youtubeIdOf(item.id).empty()) return;
  std::vector<std::string> names;
  if (path.find("://") == std::string::npos) names.push_back(path);
  for (const auto& s : item.sources) names.push_back(s.fileName);
  names.push_back(item.name);
  for (const std::string& n : names)
    if (layoutFromName(n).any()) {
      layoutName_ = n;
      return;
    }
  // None names a layout: one that speaks of VR will do.
  for (const std::string& n : names)
    if (layoutFromName(n).vr) {
      layoutName_ = n;
      return;
    }
}

void App::setVideoLayout(const std::string& id) {
  VideoLayout l;
  if (mode_ != Mode::Play || airplayViewing_ || (!id.empty() && !layoutFromId(id, l))) return;
  layoutChoice_ = id;
  if (repo_ && !layoutScope_.empty()) {
    media::TrackPrefs prefs = repo_->trackPrefs(layoutScope_);
    prefs.layout = id;
    repo_->setTrackPrefs(layoutScope_, prefs);
  }
  touchActivity();
  LOGI("layout: picked %s", id.empty() ? "auto" : id.c_str());
}

void App::updateLayout(const PlayerState& st) {
  ResolvedLayout now = layout_;
  if (mode_ == Mode::Browse || airplayViewing_) {
    now = layoutAuto_ = {};
  } else if (st.loaded && st.frameAspect > 0) {
    layoutAuto_ = resolveLayout({}, st.stereoMode, layoutName_, float(st.frameAspect));
    now = resolveLayout(layoutChoice_, st.stereoMode, layoutName_, float(st.frameAspect));
  }
  if (now.layout != layout_.layout) {
    static const char* const from[] = {"default", "name", "file", "picked"};
    LOGI("layout: %s (%s)", layoutId(now.layout).c_str(), from[int(now.source)]);
    forceVideoRender_ = true;
  }
  layout_ = now;
  const VideoLayout& l = layout_.layout;

  // mpv draws subtitles into the frame: once for each eye's picture in 3D,
  // and for a squeezed one at the shape of two whole pictures, so the letters
  // are not squeezed. Around the viewer they go on a panel instead.
  bool marked = layoutFromStereoMode(st.stereoMode).any();
  std::string mode;
  double aspect = 0;
  if (l.stereo() && !(immersive_ && l.spherical())) {
    bool sbs = l.packing == StereoPacking::SideBySide;
    mode = std::string(sbs ? "sbs2" : "ab2") + (l.swapEyes ? "r" : "l");
    double whole = double(eyeAspect(l, float(st.frameAspect))) * (sbs ? 2.0 : 0.5);
    // A hair over: mpv rounds the size down.
    if (std::fabs(whole / st.frameAspect - 1) > 0.01) aspect = whole * (sbs ? 1 + 1e-6 : 1 - 1e-6);
    if (mode == st.stereoMode && aspect == 0) mode.clear();
  } else if (marked && !l.stereo()) {
    mode = "mono";
  }
  std::string key = mode.empty() ? mode : mode + "/" + std::to_string(aspect);
  if (key != frameLayoutSent_) {
    video_->setFrameLayout(mode, aspect);
    frameLayoutSent_ = key;
  }
  bool inPicture = !(immersive_ && l.spherical());
  if (inPicture != subsInPicture_) {
    video_->setSubtitlesInPicture(inPicture);
    subsInPicture_ = inPicture;
  }

  bool around = sphere();
  if (around != sphereWas_) {
    sphereWas_ = around;
    if (around) {
      // The screen goes: let go of it. The video starts where it was.
      if (manipPointer_ >= 0) manip_.end();
      manipPointer_ = -1;
      barMoving_ = false;
      dragSettling_ = false;
      if (resetUndo_.until > 0) {
        resetUndo_.until = -1;
        ui_->setResetUndo(false);
      }
      sphereView_.start(head_, ScreenGeometry::make(shownPlacement_, anchors_.anchor(), aspect_, curve_).pose.position -
                                   head_.position);
    }
  }
  if (subtitlesH_) ui_->setSubtitle(around ? st.subText : std::string(), float(st.subScale));
}

ScreenGeometry App::shownGeometry() const {
  if (!sphere()) return ScreenGeometry::make(shownPlacement_, anchors_.anchor(), aspect_, curve_);
  ScreenPlacement def;
  def.face();
  return ScreenGeometry::make(def, sphereView_.anchor(), 16.f / 9.f, 0);
}

void App::printLayout() {
  const PlayerState& st = video_->state();
  static const char* const from[] = {"default", "name", "file", "picked"};
  std::printf("LAYOUT %s from=%s auto=%s sphere=%d yaw=%.0f panels=%.0f aspect=%.3f video=%dx%d surface=%dx%d mpv=%s\n",
              layoutId(layout_.layout).c_str(), from[int(layout_.source)], layoutId(layoutAuto_.layout).c_str(),
              int(sphere()), degrees(sphereView_.yaw()), degrees(sphereView_.panelYaw()), aspect_, st.videoWidth,
              st.videoHeight, screenSurface_ ? screenSurface_->width : 0, screenSurface_ ? screenSurface_->height : 0,
              frameLayoutSent_.empty() ? "-" : frameLayoutSent_.c_str());
  std::fflush(stdout);
}

void App::startPlayback(media::Playable p) {
  if (playback_) playback_->stop(video_->state().position);
  LoadOptions lo;
  lo.headers = p.headers;
  for (size_t i = 0; i < p.subtitles.size(); ++i) {
    const auto& s = p.subtitles[i];
    lo.subtitles.push_back({s.url, s.title.empty() ? s.language : s.title, s.language, int(i) == p.selectSubtitle});
  }
  lo.audioFile = p.audioUrl;
  lo.subtitleLanguage = p.subtitleLanguage;
  lo.subtitlesOff = p.subtitlesOff;
  if (!p.audioLanguage.empty() || !p.subtitleTrack.empty()) {
    // The plan from the repository, made on the file's own tracks.
    lo.pickTracks = [wantA = p.audioLanguage, wantS = p.subtitleTrack, signs = p.subtitleSigns](
                        const std::vector<Track>& tracks, int64_t& aid, int64_t& sid) {
      std::vector<media::TrackInfo> audio, subs;
      for (const Track& t : tracks) {
        media::TrackInfo i{int(t.id), t.lang, t.title, t.isDefault, t.forced, t.external, t.channels};
        if (t.type == "audio") audio.push_back(i);
        if (t.type == "sub" && !t.external) subs.push_back(i);
      }
      aid = media::resolveAudio(audio, wantA);
      sid = media::resolveSubtitle(subs, wantS, signs);
      LOGI("tracks: audio %lld for '%s', subtitles %lld for '%s'", (long long)aid, wantA.c_str(), (long long)sid,
           wantS.c_str());
    };
  }
  for (const auto& src : p.item.sources)
    if (src.id == p.mediaSourceId || p.mediaSourceId.empty())
      for (const auto& s : src.streams)
        if (s.type == "Video" && !lo.videoBitDepth) lo.videoBitDepth = s.bitDepth;
  beginLayout(p.item, p.local ? p.url : std::string("://"));
  video_->load(p.url, p.startPosition, lo);
  streamUrl_ = p.local ? std::string() : p.url;
  streamLoad_ = lo;
  webExpires_ = 0;
  webRefreshing_ = false;
  if (!p.local && media::isWebId(p.item.id) && p.item.id.rfind("web:url:", 0) != 0)
    webExpires_ = webStreamExpiry(p.url);
  streamBase_ = repo_ ? repo_->serverBaseUrl() : std::string();
  rebaseTo_.clear();
  bufferingSince_ = -1;
  LOGI("%s, %zu external subtitles (on: %d), start %.0f s", p.local ? "local file" : "direct play",
       p.subtitles.size(), p.selectSubtitle, p.startPosition);
  hasNext_ = false;
  upNextDismissed_ = false;
  endedAt_ = -1;
  showUpNext(false);
  videoFrameShown_ = mode_ == Mode::Play;
  media::Item item = p.item;
  playback_ = std::make_unique<media::PlaybackSession>(repo_.get(), std::move(p));
  playback_->reportSoon();  // the start report comes before the tracks are chosen
  // Comments for YouTube videos; open again if they were open for the last one.
  ui_->setCommentsAvailable(!youtubePlaying().empty());
#if MANATEE_YOUTUBE
  if (youtubePlaying().empty())
    closeComments(false);
  else if (commentsKept_)
    openComments(false);
#endif
  if (item.kind == media::ItemKind::Episode && repo_) {
    std::string id = item.id;
    repo_->nextEpisode(item, [this, id](const media::Result<media::Item>& r) {
      if (!r.ok || !playback_ || playback_->playable().item.id != id) return;
      nextItem_ = r.value;
      hasNext_ = true;
      std::string code = media::episodeCode(nextItem_);
      ui_->setUpNext(nextItem_.name, code.empty() ? nextItem_.seriesName : nextItem_.seriesName + "  \xC2\xB7  " + code,
                     repo_->image(nextItem_.primary.valid() ? nextItem_.primary : nextItem_.thumb, 320));
    });
  }
}

// A track picked by hand in the player: remembered for the show or movie,
// so the next episode starts with it.
void App::rememberTrack(bool audio, int64_t id) {
  if (!playback_ || !repo_) return;
  std::string scope = media::ownScope(playback_->playable().item);
  if (scope.empty()) return;
  const Track* t = nullptr;
  for (const Track& x : video_->state().tracks)
    if (x.id == id && x.type == (audio ? "audio" : "sub")) t = &x;
  if (!t && (audio || id != 0)) return;
  media::TrackInfo info;
  if (t) info = {int(t->id), t->lang, t->title, t->isDefault, t->forced, t->external, t->channels};
  media::TrackPrefs prefs = repo_->trackPrefs(scope);
  (audio ? prefs.audio : prefs.subtitles) = audio ? media::audioPickValue(info) : media::subtitlePickValue(t ? &info : nullptr);
  repo_->setTrackPrefs(scope, prefs);
  LOGI("tracks: kept %s '%s' for %s", audio ? "audio" : "subtitles", (audio ? prefs.audio : prefs.subtitles).c_str(),
       scope.c_str());
}

void App::stopPlayback() {
  if (airplayViewing_) {
    airplayViewing_ = false;
    airplayAttached_ = false;
    ui_->setLive(false);
    if (airplay_) {
      airplay_->relay().detach();
      // Still mirroring: the user ended it here, so UxPlay lets the phone go.
      if (airplaySession_.mirroring()) {
        LOGI("airplay: stopped watching, dropping the phone");
        airplaySession_.dropped();
        airplay_->drop();
      }
    }
    ++castVersion_;
  }
  media::Item last;
  bool played = false;
  if (playback_) {
    last = playback_->playable().item;
    played = true;
    playback_->stop(video_->state().position);
    playback_.reset();
  }
  video_->stop();
  pendingPlay_.clear();
  hasNext_ = false;
  showUpNext(false);
  ui_->closePicker(focus_, routers());
  closeComments(false);
  ui_->setCommentsAvailable(false);
  showControls(false);
  mode_ = Mode::Browse;
  beginLayout({}, {});
  aspect_ = 16.f / 9.f;
  browser_->setLoading(false);
  browser_->setBlackout(1, true);
  browser_->setBlackout(0);
  focus_.setFocus(nullptr);
  browser_->restoreFocus();
  if (played) browser_->playbackEnded(last);
}

void App::playNext() {
  if (!hasNext_ || !repo_) return;
  media::Item next = nextItem_;
  hasNext_ = false;
  showUpNext(false);
  if (playback_) playback_->stop(video_->state().position);
  std::string id = next.id;
  pendingPlay_ = id;
  repo_->playable(next, [this, id](const media::Result<media::Playable>& r) {
    if (pendingPlay_ != id || mode_ != Mode::Play) return;
    if (!r.ok) {
      LOGW("cannot play the next episode: %s", r.error.c_str());
      return;
    }
    startPlayback(r.value);
    showControls(true);
  });
}

void App::showUpNext(bool show) {
  if (show == upNextShown_) return;
  upNextShown_ = show;
  ui_->upNext.root.setVisible(show);
  ui_->setUpNextCountdown(-1);
  upNextH_->focusable = show && mode_ == Mode::Play;
  updateFocusScopes();
  if (show && !controlsShown_) focus_.setFocus(ui_->upNextPlay());
  if (!show) {
    focus_.forgetWithin(&ui_->upNext.root);
    for (auto& p : pointers_) p.router.forgetWithin(&ui_->upNext.root);
    if (mode_ == Mode::Play && !focus_.focused()) focus_.setFocus(ui_->playButton());
  }
}

#if MANATEE_YOUTUBE
std::string App::youtubePlaying() const {
  return playback_ ? media::youtubeIdOf(playback_->playable().item.id) : std::string();
}

bool App::focusInComments() const { return comments_ && comments_->isOpen() && comments_->contains(focus_.focused()); }

void App::scriptComments() {
  if (mode_ != Mode::Play) return;
  showControls(true);
  focus_.setFocus(ui_->commentsButton());
  toggleComments();
}

void App::toggleComments() {
  if (comments_->isOpen())
    closeComments(true);
  else
    openComments(true);
}

void App::openComments(bool takeFocus) {
  if (youtubePlaying().empty()) return;
  bool was = comments_->isOpen();
  comments_->open(playback_->playable().item, takeFocus);
  commentsKept_ = true;
  ui_->setCommentsOpen(true);
  commentsH_->focusable = mode_ == Mode::Play;
  updateFocusScopes();
  if (!was) LOGI("comments: open for %s, %s the screen", youtubePlaying().c_str(), commentsOver_ ? "over" : "beside");
  mainQueue_.post([] {});  // wakes an idle desktop loop to draw it
}

void App::closeComments(bool byUser) {
  if (byUser) commentsKept_ = false;
  if (!comments_ || !comments_->isOpen()) return;
  bool hadFocus = focusInComments();
  for (auto& p : pointers_) p.router.forgetWithin(&comments_->panel.root);
  comments_->close();
  ui_->setCommentsOpen(false);
  commentsH_->focusable = false;
  updateFocusScopes();
  // Focus goes back to the button that opened them.
  if (hadFocus && mode_ == Mode::Play) {
    showControls(true);
    focus_.setFocus(ui_->commentsButton());
  }
  LOGI("comments: closed%s", byUser ? "" : ", open again for the next video");
}
#else
std::string App::youtubePlaying() const { return {}; }
bool App::focusInComments() const { return false; }
void App::toggleComments() {}
void App::openComments(bool) {}
void App::closeComments(bool) {}
#endif

void App::updatePlayback(float dt) {
  const PlayerState& st = video_->state();
  if (playback_) playback_->update(time_, st.loaded, st.position, st.duration, st.paused, st.ended);
  if (mode_ != Mode::Play) return;
  bool queueNext = jellyfinFollows() && jfQueue_.hasNext();
  if (hasNext_ && !queueNext && !upNextDismissed_ && !upNextShown_ && st.loaded && st.duration > 0) {
    double remaining = st.duration - st.position;
    double lead = upNextLead(st.chapters, st.duration, kUpNextLead);
    if (st.ended || (remaining <= lead && st.position > st.duration * 0.5)) showUpNext(true);
  }
  if (st.ended && endedAt_ < 0) {
    endedAt_ = time_;
#if MANATEE_YOUTUBE
    // The phone's queue goes on to its next video.
    std::string yt = youtubePlaying();
    media::lounge::Action next;
    if (!yt.empty() && cast_.index() >= 0 && cast_.index() < int(cast_.queue().size()) &&
        cast_.queue()[cast_.index()] == yt && cast_.ended(next)) {
      LOGI("cast: video ended, next in the phone's list (%d of %zu)", cast_.index() + 1, cast_.queue().size());
      castAct(next);
      return;
    }
#endif
    // The Jellyfin phone's queue goes on to its next entry.
    if (queueNext) {
      jfQueue_.next();
      LOGI("jellyfin cast: the item ended, next in the phone's queue (%d of %d)", jfQueue_.index() + 1,
           jfQueue_.size());
      jellyfinOpen(-1, {}, media::jfremote::kUnset, media::jfremote::kUnset);
      return;
    }
  }
  if (!st.ended) endedAt_ = -1;
  if (upNextShown_ && endedAt_ >= 0) {
    float k = float((time_ - endedAt_) / kAutoplayDelay);
    ui_->setUpNextCountdown(k);
    if (k >= 1) playNext();
  } else if (upNextShown_) {
    ui_->setUpNextCountdown(-1);
  }
}

bool App::previewAt(double t, ui::Preview& out) {
  if (!playback_ || !repo_ || !textures_) return false;
  const media::Playable& p = playback_->playable();
  const media::TrickplayInfo& tp = p.trickplay;
  if (!tp.valid()) return false;
  int idx = int(t / tp.interval);
  if (tp.count > 0) idx = std::min(idx, tp.count - 1);
  int per = tp.tileColumns * tp.tileRows;
  int tile = idx / per, in = idx % per;
  const CachedTexture* tex = textures_->get(repo_->trickplayTile(p, tile));
  if (!tex || tex->width <= 0 || tex->height <= 0) return false;
  int col = in % tp.tileColumns, row = in / tp.tileColumns;
  float tw = float(tex->width), th = float(tex->height);
  out.texture = tex->id;
  out.width = tp.width;
  out.height = tp.height;
  out.uv = {col * tp.width / tw, row * tp.height / th, tp.width / tw, tp.height / th};
  return true;
}

// ---------------------------------------------------------------- surfaces

void App::ensureScreenSurface() {
  const PlayerState& s = video_->state();
  int w = s.videoWidth > 0 ? s.videoWidth : 1920;
  int h = s.videoHeight > 0 ? s.videoHeight : 1080;
  const VideoLayout& l = layout_.layout;
  bool around = immersive_ && l.spherical();
  bool sbs = l.packing == StereoPacking::SideBySide;
  auto fit = [&](int maxW, int maxH) {
    double k = std::min({1.0, double(maxW) / w, double(maxH) / h});
    w = int(std::lround(w * k));
    h = int(std::lround(h * k));
  };
  if (around) {
    // Spread over 180 or 360 degrees every pixel counts: the video's own
    // size, as far as the GPU can.
    static const int most = [] {
      GLint m = 4096;
      glGetIntegerv(GL_MAX_TEXTURE_SIZE, &m);
      return int(m);
    }();
    fit(most, most);
  } else if (l.stereo()) {
    // The cap below holds for each eye's picture. A squeezed one has half
    // its pixels made up, so it gets by with less.
    int eye = l.squeezed ? 2560 : 3840;
    fit(sbs ? 2 * eye : eye, 1 << 20);
  } else if (w > 3840) {
    // Cap at 4K-ish; mpv scales larger sources down with good filtering.
    h = int(std::lround(h * 3840.0 / w));
    w = 3840;
  }
  if (l.stereo() && !around) (sbs ? w : h) &= ~1;  // two halves of the same size
  if (!immersive_ && l.stereo()) {
    // One picture for both eyes: mpv draws the whole frame aside, and the
    // screen is as large as the left eye's part.
    if (wholeFrame_.width() != w || wholeFrame_.height() != h) {
      if (!wholeFrame_.create(w, h, GL_SRGB8_ALPHA8)) LOGE("no room for the whole 3D frame");
      forceVideoRender_ = true;
    }
    (sbs ? w : h) /= 2;
  } else if (wholeFrame_.width() > 0) {
    wholeFrame_.destroy();
    forceVideoRender_ = true;
  }
  bool sampled = around || ((placement_.curved || curve_.value > 0.001f) && !surfaces_->supportsCylinderLayers());
  if (screenSurface_ && screenSurface_->width == w && screenSurface_->height == h && screenSampled_ == sampled)
    return;
  screenSurface_ = surfaces_->createSurface(w, h, sampled, "screen");
  screenSampled_ = sampled;
  forceVideoRender_ = true;
  LOGI("screen surface %dx%d%s", w, h, around ? " (around the viewer)" : sampled ? " (drawn in projection)" : "");
}

void App::ensureBrowserSurface() {
  bool sampled = placement_.curved || curve_.value > 0.001f ? !surfaces_->supportsCylinderLayers() : false;
  if (browserSurface_ && browserSampled_ == sampled) return;
  browserSurface_ = surfaces_->createSurface(browse::Browser::kWidth, browse::Browser::kHeight, sampled, "browser");
  browserSampled_ = sampled;
  browser_->panel.root.dirty = true;
}

Vec2 App::browserPx(Vec2 local) const {
  return {(local.x / geom_.width + 0.5f) * browse::Browser::kWidth,
          (0.5f - local.y / geom_.height) * browse::Browser::kHeight};
}

bool App::scrollBrowserAt(Vec2 px, Vec2 delta) {
  ui::Node* root = browser_->focusRoot();
  return root && scrollAt(*root, px, delta);
}

// ---------------------------------------------------------------- frame

void App::update(const InputFrame& in) {
  double workStart = nowMs();
  float dt = clampf(in.dt, 0.0f, 0.1f);
  time_ = in.time;
  updateTracking(in, dt);
  // Input in the app's world: rays move by the tracking offset, controller
  // rays tilt up while ray tilt is on, and all but the mouse are smoothed.
  // Nothing reaches the UI while the app is not focused.
  InputFrame inx = in;
  if (lifecycle_ != Lifecycle::Focused) {
    inx.keys.clear();
    inx.text.clear();
    inx.navStick = {};
    for (auto& p : inx.pointers) p.active = false;
  }
  bool tilting = rayTilt_.step(dt);
  for (auto& p : inx.pointers) {
    if (!p.active) {
      if (p.id >= 0 && p.id < 3) {
        rayFilters_[p.id].reset();
        originFilters_[p.id].reset();
        clickHold_[p.id] = {};
      }
      continue;
    }
    p.ray.origin = p.ray.origin - offset_;
    if (p.source == PointerSource::Hand) handsLastSeen_ = time_;
    // Overlay mode tests where a hand points with its own ray, so the ray
    // the app uses must not tilt away from it.
    if (!dimAvailable_) rayTilt_.apply(p);
    if (p.id < 0 || p.id >= 3) continue;
    if (p.source != PointerSource::Mouse) {
      p.ray.dir = rayFilters_[p.id].update(p.ray.dir, dt);
      p.ray.origin = originFilters_[p.id].update(p.ray.origin, dt);
    }
    // Click stability: for a moment after the trigger goes down the ray
    // stays where it was, unless the hand turns well past it.
    ClickHold& ch = clickHold_[p.id];
    if (p.select && !ch.selectWas) {
      ch.until = time_ + smoothing::kClickHold;
      ch.ray = p.ray;
    }
    ch.selectWas = p.select;
    if (p.select && time_ < ch.until) {
      if (angleBetween(p.ray.dir, ch.ray.dir) > radians(smoothing::kClickHoldDeg))
        ch.until = -1;
      else
        p.ray = ch.ray;
    }
  }
  video_->poll();
  mainQueue_.drain();
  if (textures_) textures_->update(time_);
  const PlayerState& st = video_->state();
  bool moving = tilting;

  if (!anchors_.valid()) {
    anchors_.start(head_);
    if (pinnedAtStart_) anchors_.setMode(Placement::Pinned, head_);
    else anchors_.setMode(followOn_ ? Placement::Follow : Placement::Lock, head_);
  }
  {
    // Plane mode follow: not while grabbing.
    int follows = anchors_.follows(), moves = anchors_.pinFollow().moves();
    bool followAllowed = planeMode_ && manipPointer_ < 0;
    moving |= anchors_.update(head_, dt, followAllowed, manipPointer_ >= 0);
    if (anchors_.follows() != follows) {
      LOGI("plane mode: screen follows (%.0f degrees)", degrees(anchors_.offCenter()));
      // The anchor glides to the head: the screen faces its origin again.
      placement_.viewer = {};
      placement_.face();
    }
    if (anchors_.pinFollow().moves() != moves) {
      const PinFollow& pf = anchors_.pinFollow();
      LOGD("pinned: screen follows (%.1f degrees aside, %.1f up, %.2f m aside, %.2f m up)", degrees(pf.yawOff()),
           degrees(pf.pitchOff()), pf.posOff(), pf.heightOff());
    }
  }

  // Coming back after the session was lost: open paused where it was.
  if (pauseOnLoad_ && st.loaded && st.duration > 0) {
    video_->setPaused(true);
    pauseOnLoad_ = false;
  }

  rebaseStream(st);
  refreshWebStream(st);

  // AirPlay: once mpv listens, the relay hands over the stream.
  if (airplayViewing_ && !airplayAttached_ && st.loaded && airplay_) {
    airplay_->relay().attach();
    airplayAttached_ = true;
    LOGI("airplay: player ready after %.0f ms", (time_ - airplayOpenedAt_) * 1000);
  }
  // Starting: the browser shows until the first frame of the new file.
  if (mode_ == Mode::Starting) {
    if (airplayViewing_ && !st.error.empty()) {
      LOGW("airplay: the player could not open the stream");
      stopPlayback();
      showNotice("Could not show the screen");
    } else if (!st.error.empty() && !pendingPlay_.empty() && playback_) {
      LOGW("playback failed to start");
      playErrorId_ = pendingPlay_;
      playError_ = "Could not open the stream";
      stopPlayback();
    } else if (st.loaded && st.videoWidth > 0 && videoFrameShown_) {
      mode_ = Mode::Play;
      browser_->setLoading(false);
      if (airplayViewing_) {
        LOGI("airplay: first picture after %.0f ms, %dx%d", (time_ - airplayOpenedAt_) * 1000, st.videoWidth,
             st.videoHeight);
        showControls(false);
      } else {
        showControls(opts_.showControlsAtStart);
      }
      focus_.setFocus(ui_->playButton());
    }
  }

  updateLayout(st);
  if (mode_ == Mode::Play) {
    if (st.videoAspect > 0.1) aspect_ = float(st.videoAspect);
    if (!layout_.layout.plain() && st.frameAspect > 0) aspect_ = eyeAspect(layout_.layout, float(st.frameAspect));
  } else {
    aspect_ = 16.f / 9.f;
  }
  curve_.set(placement_.curved ? 1.f : 0.f);
  moving |= curve_.step(dt);
  ensureScreenSurface();
  ensureBrowserSurface();

  // Ease the shown placement toward the target: closely during a drag and
  // until it settles after one, else more slowly (recenter, reset).
  // The quick ease hands back to the normal one 0.3 s after the release,
  // also when the target keeps moving (Follow).
  if (manipPointer_ >= 0) {
    dragSettling_ = true;
    lastDragAt_ = time_;
  } else if (dragSettling_ && time_ - lastDragAt_ > 0.3) {
    dragSettling_ = false;
  }
  {
    // During a drag and its settle the screen faces the head where it is
    // now, both the target and the screen shown.
    if (dragSettling_) {
      placement_.viewer = anchors_.anchor().inverse().transform(head_.position);
      placement_.face();
    }
    // Whatever changed the size or the distance, the size limits hold.
    placement_.clampSize();
    float k = smoothK(dt, dragSettling_ ? smoothing::kDragEase : 0.13f);
    moving |= easeShown(shownPlacement_, placement_, k, dragSettling_);
  }
  if (sphere()) {
    moving |= sphereView_.update(head_, dt, controlsShown_ || controlsFade_.value > 0.01f, !st.subText.empty());
  }
  geom_ = shownGeometry();
  // Undo of a reset: offered for a few seconds, gone once the screen is grabbed.
  if (resetUndo_.until > 0) {
    if (time_ > resetUndo_.until || manipPointer_ >= 0) {
      resetUndo_.until = -1;
      ui_->setResetUndo(false);
    } else {
      moving = true;
    }
  }

  if (inx.userActive && controlsShown_) touchActivity();
  layoutPanels();
  updateFocusScopes();
  {
    ViewState v;
    v.environmentName = findEnvironment(envs_, envId_).name;
    v.passthrough = passthroughOn_;
    v.passthroughAvailable = passthroughAvailable_;
    v.brightness = brightness_;
    v.dimAvailable = dimAvailable_;
    v.backgroundDim = backgroundDim_;
    v.night = night_;
    v.plane = planeMode_;
    v.follow = followOn_;
    v.placement = placementMode();
    v.sphere = sphere();
    v.layout = layout_.layout;
    v.layoutPicked = layout_.source == LayoutSource::Choice;
    v.layoutFound = layoutAuto_;
    ui_->sync(st, placement_.curved, v);
  }
#if MANATEE_YOUTUBE
  comments_->update();
  // Right from the Comments button lands on the comment in view at the top.
  ui_->commentsButton()->navNext[int(ui::Dir::Right)] =
      comments_->isOpen() && mode_ == Mode::Play ? comments_->entry() : nullptr;
#endif
  for (auto& h : panels_.all())
    if (h->panel->root.visible) h->panel->update(0, fonts_);

  // Pointers
  screenHovered_ = false;
  hover_ = {};
  barHovered_ = false;
  for (int i = 0; i < 3; ++i) {
    PointerCtx& ctx = pointers_[i];
    const PointerState* found = nullptr;
    for (auto& p : inx.pointers)
      if (p.id == i) found = &p;
    if (!found || !found->active) {
      if (ctx.router.hovered() || ctx.router.down()) ctx.router.cancel();
      if (manipPointer_ == i) {
        manip_.end();
        manipPointer_ = -1;
        barMoving_ = false;
        configDirty_ = true;
      }
      ctx.hasHit = false;
      ctx.isActive = false;
      ctx.target = PointerCtx::Target::None;
      ctx.selectWas = ctx.grabWas = false;
      ctx.pendingClick = false;
      ctx.browserPress = false;
      ctx.handle = {};
      continue;
    }
    handlePointer(*found, ctx, dt);
  }
  // A drag set the target geometry for its hits; the frame shows the eased
  // screen.
  if (dragSettling_) geom_ = shownGeometry();

  // Typed text goes to the browser's text field.
  if (!inx.text.empty() && mode_ == Mode::Browse) {
    std::string run;
    for (char c : inx.text) {
      if (c == '\b') {
        if (!run.empty()) browser_->text(run), run.clear();
        browser_->erase();
      } else {
        run += c;
      }
    }
    if (!run.empty()) browser_->text(run);
  }

  // Keys, plus thumbstick turned into repeating presses.
  std::vector<NavKey> keys = inx.keys;
  {
    // The stick always moves focus, ray or no ray.
    Vec2 s = inx.navStick;
    int dir = -1;
    if (std::fabs(s.x) > kStickThreshold || std::fabs(s.y) > kStickThreshold)
      dir = std::fabs(s.x) > std::fabs(s.y) ? (s.x > 0 ? int(NavKey::Right) : int(NavKey::Left))
                                            : (s.y > 0 ? int(NavKey::Up) : int(NavKey::Down));
    if (dir != stickDir_) {
      stickDir_ = dir;
      if (dir >= 0) {
        keys.push_back(NavKey(dir));
        stickNext_ = time_ + kStickFirstRepeat;
      }
    } else if (dir >= 0 && time_ >= stickNext_) {
      keys.push_back(NavKey(dir));
      stickNext_ = time_ + kStickRepeat;
    }
    if (dir >= 0) moving = true;  // keep frames coming for repeats
  }
  for (NavKey k : keys) {
    if (k == NavKey::RayTilt) {
      setRayTilt(!rayTilt_.on());
      continue;
    }
    if (k == NavKey::Up || k == NavKey::Down || k == NavKey::Left || k == NavKey::Right) {
      // Stick after ray: carry on from the item under the ray, if the ray
      // moved there since the last step.
      focusFromHover();
      lastNavAt_ = time_;
    }
    if (mode_ == Mode::Play)
      handleKey(k);
    else
      handleBrowseKey(k);
  }

  updatePlayback(dt);
  castTick();
  pushMediaState();

  // Auto-hide while playing.
  if (mode_ == Mode::Play) {
    bool pointerOnUi = false;
#if MANATEE_YOUTUBE
    // The comments panel stays while the controls hide.
    for (auto& p : pointers_) pointerOnUi |= p.target == PointerCtx::Target::Panel && p.panel != commentsH_;
#else
    for (auto& p : pointers_) pointerOnUi |= p.target == PointerCtx::Target::Panel;
#endif
    if (controlsShown_ && !st.paused && !st.ended && ui_->pickerKind() == PlayerUI::Picker::None &&
        !pointerOnUi && !ui_->scrub()->dragging() && time_ - lastActivity_ > kControlsTimeout)
      showControls(false);
    if (st.paused && !controlsShown_ && lastState_.paused != st.paused) showControls(true);
  }

  bool barShown = mode_ == Mode::Play ? controlsShown_ : quickShown_;
  controlsFade_.set(barShown ? 1.f : 0.f);
  moving |= controlsFade_.step(dt);
  upNextFade_.set(upNextShown_ && mode_ == Mode::Play ? 1.f : 0.f);
  moving |= upNextFade_.step(dt);
  // Hands have no Back or Menu button: a dock shows while hands are in use.
  // In overlay mode controller buttons may not reach the app at all, so it
  // shows with the controls and on every page: the laser alone is enough.
  bool dockForLaser = dimAvailable_ && (mode_ != Mode::Play || controlsShown_);
  dockFade_.set(dockForLaser || time_ - handsLastSeen_ < 4.0 ? 1.f : 0.f);
  moving |= dockFade_.step(dt);
  badgeFade_.set(stab_.fallback() && !planeMode_ ? 1.f : 0.f);
  moving |= badgeFade_.step(dt);
  ui_->dock.setOpacity(ui::ease::outCubic(dockFade_));
  // Quit shows with the dock, in overlay mode.
  ui_->quit.setOpacity(ui::ease::outCubic(dockFade_));
  ui_->badge.setOpacity(ui::ease::outCubic(badgeFade_));
  noticeFade_.set(time_ < noticeUntil_ ? 1.f : 0.f);
  moving |= noticeFade_.step(dt) || time_ < noticeUntil_;
  ui_->notice.setOpacity(ui::ease::outCubic(noticeFade_));
  float fade = ui::ease::outCubic(controlsFade_);
  ui_->controls.setOpacity(fade);
  ui_->quickBar.setOpacity(fade);
  ui_->picker.setOpacity(fade);
  ui_->upNext.setOpacity(ui::ease::outCubic(upNextFade_));
#if MANATEE_YOUTUBE
  commentsFade_.set(comments_->isOpen() && mode_ == Mode::Play ? 1.f : 0.f);
  moving |= commentsFade_.step(dt);
  comments_->panel.setOpacity(ui::ease::outCubic(commentsFade_));
#endif

  // Lift subtitles above the controls while they show.
  {
    int pos = subPosUser_;
    if (controlsShown_ && !controlsBelow_ && geom_.height > 0) {
      float boxH = controlsTop_ + geom_.height * 0.5f;
      int lift = int(std::ceil(boxH / geom_.height * 100.0f)) + 2;
      pos = std::min(pos, 100 - lift);
    }
    if (pos != subPosApplied_) {
      video_->setSubtitlePosition(pos);
      subPosApplied_ = pos;
    }
  }

  updateFocusScopes();  // keys may have opened or closed the picker
  focus_.validate();
  for (auto& h : panels_.all())
    if (h->shown) moving |= h->panel->update(dt, fonts_) && h->panel->animating();
  if (mode_ != Mode::Play) {
    moving |= browser_->update(dt, fonts_);
    if (mode_ == Mode::Browse && !focus_.focused()) {
      if (ui::Node* f = browser_->defaultFocus(); f && f->shown()) focus_.setFocus(f);
    }
  }
  // No stills while a video plays or opens.
  if (stills_) stills_->endFrame(mode_ == Mode::Browse);
  if (textures_ && textures_->busy()) moving |= !mainQueue_.empty();

  // Handles: in while a pointer moves on the screen or drags it, out once
  // it rests. The handle under the ray eases to hot.
  {
    bool want = manipPointer_ >= 0;
    for (auto& p : pointers_) {
      bool onScreen = p.target == PointerCtx::Target::Screen || p.target == PointerCtx::Target::Corner ||
                      p.target == PointerCtx::Target::Browser || p.target == PointerCtx::Target::Bar;
      if (p.isActive && p.hasHit && onScreen && time_ - p.lastMove < kCursorIdle) want = true;
    }
    handleFade_.set(want ? 1.f : 0.f);
    moving |= handleFade_.step(dt);
    for (int c = 0; c < 4; ++c) {
      cornerHot_[c].set(c == hover_.corner && !hover_.rotate ? 1.f : 0.f);
      ringHot_[c].set(c == hover_.corner && hover_.rotate ? 1.f : 0.f);
      moving |= cornerHot_[c].step(dt);
      moving |= ringHot_[c].step(dt);
    }
    barHot_.set(barHovered_ ? 1.f : 0.f);
    moving |= barHot_.step(dt);
  }

  // Cursor and handle fades need frames until they finish.
  for (auto& p : pointers_)
    if (p.hasHit && time_ - p.lastMove < kCursorIdle + 0.5) moving = true;

  // The lights (the environment's brightness, with dimming on) go down
  // while a film plays and come back on pause or in the browser.
  // Passthrough fades in over the environment and out again.
  bool dimmed = mode_ == Mode::Play && st.loaded && !st.paused;
  ambient_.set(dimmed ? 0.f : 1.f);
  moving |= ambient_.step(dt);
  passthrough_.set(passthroughAvailable_ && passthroughOn_ ? 1.f : 0.f);
  moving |= passthrough_.step(dt);
  moving |= stepEnvironment(dt);
  // Out of focus (the system menu or passthrough over the app) everything
  // fades out; playback goes on.
  moving |= focusFade_.step(lifecycle_ == Lifecycle::Focused, dt);

  if (configDirty_ && manipPointer_ < 0) {
    if (configSaveAt_ == 0) configSaveAt_ = time_ + 1.0;
    if (time_ >= configSaveAt_) {
      saveConfig();
      configSaveAt_ = 0;
    }
  }

  animating_ = moving || manipPointer_ >= 0 || mode_ == Mode::Starting;
  lastState_ = st;
  buildScene();
  writeTrace(in);
  lastWorkMs_ = nowMs() - workStart;
}

ScreenGeometry::Handle App::handleFor(const PointerCtx& ctx, Vec2 l) const {
  // Hysteresis: a handle already under the ray keeps a zone a quarter
  // larger, so a shaking hand on its edge does not flicker.
  if (ctx.handle.corner >= 0) {
    ScreenGeometry::Handle h = geom_.handleAt(l, 1.25f);
    if (h.corner == ctx.handle.corner) {
      // Between resize and turn, the old one wins near the line.
      ScreenGeometry::Handle strict = geom_.handleAt(l);
      if (strict.corner == h.corner && strict.rotate != ctx.handle.rotate) {
        float z = geom_.cornerZone();
        float u = std::max(std::fabs(l.x) - geom_.width * 0.5f, 0.f);
        float v = std::max(std::fabs(l.y) - geom_.height * 0.5f, 0.f);
        float r = std::hypot(u, v) / z;
        if (std::fabs(r - ScreenGeometry::kResizeOut) < 0.12f) strict.rotate = ctx.handle.rotate;
      }
      return strict.corner >= 0 ? strict : h;
    }
  }
  return geom_.handleAt(l);
}

void App::tick(const PointerState& p) {
  if (p.source == PointerSource::Controller) haptics_.push_back({p.id, 0.1f, 0.006f});
}

void App::beginRotate(const PointerState& p, PointerCtx& ctx, Vec2 local) {
  manipPointer_ = p.id;
  manipHandle_ = ctx.handle;
  rotateTurned_ = false;
  if (rotateTapPointer_ == p.id && time_ - rotateTapAt_ < 0.45) {
    // A double press on a ring: level again.
    rotateTapAt_ = -100;
    rotateTurned_ = true;  // its release is not the first press of another
    if (placement_.roll != 0) {
      placement_.roll = 0;
      placement_.face();
      geom_ = ScreenGeometry::make(placement_, anchors_.anchor(), aspect_, curve_);
      shownPlacement_ = placement_;
      tick(p);
      configDirty_ = true;
    }
    showNotice("Level");
  }
  // Hits during the turn use the surface as it is now.
  auto h = geom_.hit(p.ray, 1e6f);
  manip_.beginRotate(placement_, geom_, h ? h->local : local);
}

void App::focusFromHover() {
  ui::Node* best = nullptr;
  double newest = lastNavAt_;
  for (auto& p : pointers_) {
    ui::Node* h = p.router.hovered();
    if (!p.isActive || !h || p.lastMove <= newest || time_ - p.lastMove > kCursorIdle) continue;
    if (!focus_.reachable(h)) continue;
    best = h;
    newest = p.lastMove;
  }
  if (best && best != focus_.focused()) focus_.setFocus(best, false);
}

void App::handlePointer(const PointerState& p, PointerCtx& ctx, float dt) {
  bool selPress = p.select && !ctx.selectWas;
  bool grabPress = p.grab && !ctx.grabWas;
  ctx.moved = angleBetween(p.ray.dir, ctx.prevDir) > 0.05f || !ctx.isActive;
  ctx.prevDir = p.ray.dir;
  ctx.selectWas = p.select;
  ctx.grabWas = p.grab;
  if (angleBetween(p.ray.dir, ctx.lastDir) > 0.35f || selPress || grabPress || p.push != 0) {
    ctx.lastDir = p.ray.dir;
    ctx.lastMove = time_;
  }
  ctx.isActive = true;
  ctx.drawRay = p.drawRay;
  ctx.shown = p.shown;
  ctx.origin = p.ray.origin;
  ctx.dir = p.ray.dir;
  ctx.source = p.source;
  ctx.selectDown = p.select || p.grab;
  if (selPress) ctx.pressRay = p.ray;
  // A press that turned further than the slop is a drag: it scrolls or
  // moves things and never clicks.
  bool beyondSlop = p.select && angleBetween(p.ray.dir, ctx.pressRay.dir) > kClickSlopDeg;
  // Once the cursor has faded, nothing shows as hovered.
  bool idle = !p.select && time_ - ctx.lastMove > kCursorIdle + 0.4;

  // An ongoing move, resize or turn owns this pointer until release.
  if (manipPointer_ == p.id) {
    if (!(p.select || p.grab)) {
      if (manip_.mode() == ScreenManipulator::Mode::Rotate && !rotateTurned_) {
        // A press on a ring that did not turn: maybe the first of two.
        rotateTapAt_ = time_;
        rotateTapPointer_ = p.id;
      }
      if (manip_.mode() == ScreenManipulator::Mode::Rotate)
        LOGI("screen turned to %.0f degrees", degrees(placement_.roll));
      manip_.end();
      manipPointer_ = -1;
      barMoving_ = false;
      configDirty_ = true;
    } else {
      if (manip_.mode() == ScreenManipulator::Mode::Move) {
        manip_.updateMove(placement_, anchors_.anchor(), p.ray, head_.position, p.stick.y, dt, p.push);
        // Stick sideways while grabbing resizes: no arm movement needed.
        if (std::fabs(p.stick.x) > 0.2f)
          placement_.width = ScreenManipulator::clampWidth(placement_.width * std::exp(p.stick.x * dt * 1.0f),
                                                           length(placement_.center - placement_.viewer));
      } else if (manip_.mode() == ScreenManipulator::Mode::Resize) {
        manip_.updateResize(placement_, geom_, p.ray);
      } else if (manip_.updateRotate(placement_, p.ray)) {
        // A step: a tick in the hand and the angle over the screen.
        rotateTurned_ = true;
        tick(p);
        char deg[32];
        std::snprintf(deg, sizeof deg, "%d\xC2\xB0", int(std::lround(degrees(placement_.roll))));
        showNotice(placement_.roll == 0 ? std::string("Level") : std::string(deg));
      }
      // Hits during the drag use the target; what shows eases after it.
      geom_ = ScreenGeometry::make(placement_, anchors_.anchor(), aspect_, curve_);
      if (auto h = geom_.hit(p.ray, 1e6f)) {
        ctx.hasHit = true;
        ctx.hitPoint = h->point;
        ctx.hitNormal = geom_.normal(h->local.x);
        ctx.hitT = h->t;
      }
      screenHovered_ = true;
      if (manip_.mode() != ScreenManipulator::Mode::Move) hover_ = manipHandle_;
      if (barMoving_) barHovered_ = true;
      touchActivity();
      return;
    }
  }

  // A press that started on a panel keeps going to that panel (scrub drags,
  // list drags).
  if (ctx.router.down() && ctx.panel) {
    float d;
    Vec2 px;
    if (PanelHost::project(*ctx.panel, p.ray, d, px)) {
      ui::Node& root = ctx.panel->panel->root;
      ctx.router.update(&root, ui::hitTest(root, px), px, p.select, beyondSlop, time_);
      ctx.hasHit = true;
      ctx.hitPoint = p.ray.at(d);
      ctx.hitNormal = ctx.panel->pl.pose.orientation.rotate({0, 0, 1});
      ctx.hitT = d;
      touchActivity();
      return;
    }
  }
  // Same for a press on the library: a click, a finger scroll, or (where
  // nothing scrolls) a drag that moves the screen.
  if (ctx.browserPress && mode_ == Mode::Browse) {
    if (auto h = geom_.hit(p.ray, 1e3f)) {
      Vec2 px = browserPx(h->local);
      ui::Node* root = browser_->focusRoot();
      ctx.router.update(root, root ? ui::hitTest(*root, px) : nullptr, px, p.select, beyondSlop, time_);
      ctx.hasHit = true;
      ctx.hitPoint = h->point;
      ctx.hitNormal = geom_.normal(h->local.x);
      ctx.hitT = h->t;
      if (ctx.router.unclaimedDrag()) {
        // Start from the press ray so the screen does not jump by the slop.
        ctx.router.cancel();
        ctx.browserPress = false;
        manip_.beginMove(placement_, anchors_.anchor(), ctx.pressRay, ctx.pressT);
        manip_.updateMove(placement_, anchors_.anchor(), p.ray, head_.position, 0, 0, 0);
        manipPointer_ = p.id;
        touchActivity();
        return;
      }
      if (ctx.router.scrolling()) touchActivity();
      if (!p.select) ctx.browserPress = false;
      return;
    }
    ctx.router.cancel();
  }
  ctx.browserPress = false;

  // Hit test, nearest first: panels sit in front of the screen.
  float bestT = 1e9f;
  ctx.target = PointerCtx::Target::None;
  ctx.panel = nullptr;
  ctx.hasHit = false;
  Vec2 bestPx;
  if (HostedPanel* h = panels_.hit(p.ray, bestT, bestPx)) {
    ctx.target = PointerCtx::Target::Panel;
    ctx.panel = h;
    ctx.hitNormal = h->pl.pose.orientation.rotate({0, 0, 1});
  } else {
    bestT = 1e9f;
  }
  // The picture, and the handles outside its corners. Inside the picture
  // the picture always wins, so its corners stay clickable.
  // A video all around has no edges to hold.
  const bool around = sphere();
  std::optional<SurfaceHit> sh;
  ScreenGeometry::Handle handle;
  if (auto h = around ? std::nullopt : geom_.hit(p.ray, geom_.handleReach(1.25f)); h && h->t < bestT) {
    handle = handleFor(ctx, h->local);
    bool inside = std::fabs(h->local.x) <= geom_.width * 0.5f && std::fabs(h->local.y) <= geom_.height * 0.5f;
    if (handle.corner >= 0 || inside) {
      sh = h;
      bestT = h->t;
      ctx.target = handle.corner >= 0 ? PointerCtx::Target::Corner : PointerCtx::Target::Screen;
      ctx.panel = nullptr;
      ctx.hitNormal = geom_.normal(h->local.x);
    }
  }
  int corner = handle.corner;
  ctx.handle = handle;
  // The grab bar under the screen, where nothing nearer took the ray.
  std::optional<SurfaceHit> barHit;
  if (!around && ctx.target != PointerCtx::Target::Screen && ctx.target != PointerCtx::Target::Corner) {
    GrabBar b = grabBar();
    if (auto h = geom_.hit(p.ray, b.halfLength + b.reach + geom_.height); h && h->t < bestT && onGrabBar(h->local)) {
      barHit = h;
      bestT = h->t;
      ctx.target = PointerCtx::Target::Bar;
      ctx.panel = nullptr;
    }
  }
  if (barHit) {
    // Select or squeeze on the bar moves the screen, as squeeze does
    // anywhere on it.
    if (ctx.router.hovered() || ctx.router.down()) ctx.router.cancel();
    barHovered_ = true;
    screenHovered_ = true;
    ctx.hasHit = true;
    ctx.hitPoint = barHit->point;
    ctx.hitNormal = geom_.normal(barHit->local.x);
    ctx.hitT = barHit->t;
    ctx.pendingClick = false;
    if ((selPress || grabPress) && manipPointer_ < 0) {
      manip_.beginMove(placement_, anchors_.anchor(), p.ray, barHit->t);
      manipPointer_ = p.id;
      barMoving_ = true;
      touchActivity();
    }
    return;
  }

  if (ctx.target == PointerCtx::Target::Panel) {
    ui::Node& root = ctx.panel->panel->root;
    ctx.router.update(&root, idle ? nullptr : ui::hitTest(root, bestPx), bestPx, p.select, false, time_);
    // The wheel scrolls a list under it (the comments).
    if (p.push != 0 && !p.grab) scrollAt(root, bestPx, {0, -p.push * kWheelStep});
    ctx.hasHit = true;
    ctx.hitPoint = p.ray.at(bestT);
    ctx.hitT = bestT;
    ctx.pendingClick = false;
    if (selPress) touchActivity();
    return;
  }

  // The screen shows the library: the item under the pointer shows hover; a
  // press goes to the router (click or finger scroll); the wheel scrolls
  // what is under it. Squeeze still grabs the screen, corners still resize.
  if (sh && corner < 0 && mode_ == Mode::Browse && manipPointer_ < 0 && !grabPress) {
    Vec2 px = browserPx(sh->local);
    ui::Node* root = browser_->focusRoot();
    ui::Node* hit = root && !idle ? ui::hitTest(*root, px) : nullptr;
    ctx.router.update(root, hit, px, p.select, false, time_);
    if (selPress) {
      ctx.browserPress = true;
      ctx.pressT = sh->t;
    }
    if (p.push != 0 && !p.grab) scrollBrowserAt(px, {0, -p.push * kWheelStep});
    ctx.target = PointerCtx::Target::Browser;
    ctx.hasHit = true;
    ctx.hitPoint = sh->point;
    ctx.hitT = sh->t;
    ctx.pendingClick = false;
    screenHovered_ = true;
    return;
  }
  if (ctx.router.hovered() || ctx.router.down()) ctx.router.cancel();
  if (around) {
    // The picture is everywhere a panel is not: a click on it shows or
    // hides the controls, as on the screen.
    if (selPress) ctx.pendingClick = true;
    if (beyondSlop) ctx.pendingClick = false;
    if (ctx.pendingClick && !p.select) {
      ctx.pendingClick = false;
      showControls(!controlsShown_);
    }
    return;
  }
  if (!sh) {
    ctx.pendingClick = false;
    // A controller trigger pointed at nothing accepts the focused item, so
    // stick and trigger are enough with the ray anywhere.
    if (selPress && p.source == PointerSource::Controller && manipPointer_ < 0 && !dimAvailable_) {
      if (mode_ == Mode::Play)
        handleKey(NavKey::Accept);
      else
        handleBrowseKey(NavKey::Accept);
    }
    return;
  }

  ctx.hasHit = true;
  ctx.hitPoint = sh->point;
  ctx.hitT = sh->t;
  screenHovered_ = true;
  if (corner >= 0) hover_ = handle;

  if (manipPointer_ < 0) {
    if (corner >= 0 && (selPress || grabPress)) {
      if (handle.rotate) {
        beginRotate(p, ctx, sh->local);
      } else {
        manip_.beginResize(placement_, geom_, corner, sh->local);
        manipPointer_ = p.id;
        manipHandle_ = handle;
      }
      ctx.pendingClick = false;
      touchActivity();
      return;
    }
    if (grabPress) {
      manip_.beginMove(placement_, anchors_.anchor(), p.ray, sh->t);
      manipPointer_ = p.id;
      ctx.pendingClick = false;
      touchActivity();
      return;
    }
    if (selPress) {
      ctx.pendingClick = true;
      ctx.pressT = sh->t;
    }
  }
  if (ctx.pendingClick && beyondSlop && manipPointer_ < 0) {
    // Select held and dragged on the picture: move the screen. Start from
    // the press ray so the screen does not jump by the slop angle.
    manip_.beginMove(placement_, anchors_.anchor(), ctx.pressRay, ctx.pressT);
    manip_.updateMove(placement_, anchors_.anchor(), p.ray, head_.position, 0, 0, 0);
    manipPointer_ = p.id;
    ctx.pendingClick = false;
    touchActivity();
    return;
  }
  if (ctx.pendingClick && !p.select) {
    ctx.pendingClick = false;
    if (mode_ == Mode::Play) showControls(!controlsShown_);
  }
}

void App::handleKey(NavKey k) {
  // Reading the comments does not keep the controls up.
  bool inComments = focusInComments();
  if (!inComments) touchActivity();
#if MANATEE_YOUTUBE
  if (inComments && k != NavKey::Menu && k != NavKey::Recenter && k != NavKey::PlayPause) {
    ui::Node* f = focus_.focused();
    switch (k) {
      case NavKey::Back:
        // Out of the replies, else back to the player (the panel stays).
        if (!comments_->closeReplies()) {
          showControls(true);
          focus_.setFocus(ui_->commentsButton());
        }
        break;
      case NavKey::Accept:
        f->trigger();
        f->pressAnim.value = 1;
        break;
      default: {
        ui::Dir d = k == NavKey::Up     ? ui::Dir::Up
                    : k == NavKey::Down ? ui::Dir::Down
                    : k == NavKey::Left ? ui::Dir::Left
                                        : ui::Dir::Right;
        // Focus stays in the panel; left past its edge goes back to the
        // player, to the Comments button.
        const PanelPlacement& pl = commentsH_->pl;
        focus_.setScopes({{&comments_->panel.root, pl.sharedOffset, pl.metersPerPx, false}});
        bool moved = focus_.move(d);
        updateFocusScopes();
        if (!moved && d == ui::Dir::Left) {
          showControls(true);
          focus_.setFocus(ui_->commentsButton());
        }
        break;
      }
    }
    return;
  }
#endif
  switch (k) {
    case NavKey::Back:
      // Up one level: picker, comments, controls, Up Next, then out of
      // playback.
      if (ui_->pickerKind() != PlayerUI::Picker::None)
        ui_->closePicker(focus_, routers());
#if MANATEE_YOUTUBE
      else if (comments_->isOpen())
        closeComments(false);  // a step out of the player: kept for the next video
#endif
      else if (controlsShown_)
        showControls(false);
      else if (upNextShown_) {
        upNextDismissed_ = true;
        showUpNext(false);
      } else
        stopPlayback();
      break;
    case NavKey::Menu: showControls(!controlsShown_); break;
    case NavKey::Recenter: recenter(); break;
    case NavKey::PlayPause: {
      const PlayerState& s = video_->state();
      if (!airplayViewing_) video_->setPaused(!(s.paused || s.ended));
      showControls(true);
      break;
    }
    case NavKey::Accept: {
      // While the controls are hidden or still fading in, Accept only
      // brings them up (or takes the Up Next prompt).
      ui::Node* f = focus_.focused();
      bool onUpNext = false;
      for (ui::Node* n = f; n; n = n->parent) onUpNext |= n == &ui_->upNext.root;
      if (onUpNext && upNextShown_) {
        f->trigger();
        f->pressAnim.value = 1;
      } else if (!controlsShown_ || controlsFade_.value < 0.5f) {
        showControls(true);
      } else if (f) {
        f->trigger();
        f->pressAnim.value = 1;  // brief press flash
      }
      break;
    }
    default: {
      if (!controlsShown_ && !(upNextShown_ && focus_.focused() == ui_->upNextPlay())) {
        showControls(true);
        break;
      }
      ui::Dir d = k == NavKey::Up     ? ui::Dir::Up
                  : k == NavKey::Down ? ui::Dir::Down
                  : k == NavKey::Left ? ui::Dir::Left
                                      : ui::Dir::Right;
      focus_.move(d);
      break;
    }
  }
}

void App::handleBrowseKey(NavKey k) {
  if (mode_ == Mode::Starting) {
    if (k == NavKey::Back) stopPlayback();
    return;
  }
  switch (k) {
    case NavKey::Back:
      if (ui_->pickerKind() != PlayerUI::Picker::None)
        ui_->closePicker(focus_, routers());
      else if (quickShown_)
        setQuickBar(false);
      else
        browser_->back();
      break;
    case NavKey::Menu: setQuickBar(!quickShown_); break;
    case NavKey::Recenter: recenter(); break;
    case NavKey::PlayPause: {
      // Plays the focused card straight away.
      for (ui::Node* n = focus_.focused(); n; n = n->parent)
        if (auto* c = dynamic_cast<browse::Card*>(n); c && c->hasItem()) {
          if (media::isPlayable(c->item())) play(c->item(), false);
          break;
        }
      break;
    }
    case NavKey::Accept:
      if (ui::Node* f = focus_.focused()) {
        f->trigger();
        f->pressAnim.value = 1;
      }
      break;
    default: {
      ui::Dir d = k == NavKey::Up     ? ui::Dir::Up
                  : k == NavKey::Down ? ui::Dir::Down
                  : k == NavKey::Left ? ui::Dir::Left
                                      : ui::Dir::Right;
      if (!focus_.focused()) {
        if (ui::Node* f = browser_->defaultFocus()) focus_.setFocus(f);
      } else {
        focus_.move(d);
      }
      break;
    }
  }
}

void App::layoutPanels() {
  float dist = std::max(length(geom_.pose.position - head_.position), 0.4f);
  float mpp = dist * std::tan(radians(1.0f)) / kPanelPxPerDegree;
  auto curveLift = [&](float halfWidth) {
    if (geom_.flat()) return 0.f;
    float th = std::min(halfWidth / geom_.radius, 1.5f);
    return geom_.radius * (1 - std::cos(th));
  };
  const float margin = 20;  // transparent texture margin, px
  auto sizeAt = [&](HostedPanel* h, float m) {
    h->pl.metersPerPx = m;
    h->pl.width = h->panel->width * m;
    h->pl.height = h->panel->height * m;
  };
  auto size = [&](HostedPanel* h) { sizeAt(h, mpp); };

  // Controls: over the bottom of the picture, or under it when the
  // picture is too narrow to hold them. On a picture so tall that its
  // bottom is far below the eyes they stop higher up. What hangs under the
  // screen (quick bar, dock, Quit, badge) stays under it either way; the
  // screen's largest size (ScreenManipulator::kMaxAngle) keeps it in reach.
  PanelPlacement& cpl = controlsH_->pl;
  float boxW = (ui_->controls.width - 2 * margin) * mpp;
  float boxH = (PlayerUI::kControlsH - 2 * margin) * mpp;
  controlsBelow_ = geom_.width < boxW * 1.2f;
  float overBottom = -geom_.height * 0.5f + geom_.height * 0.03f;
  float lowest = -dist * std::tan(radians(kControlsLowestDeg));
  bool raised = !controlsBelow_ && overBottom < lowest;
  if (raised) overBottom = lowest;
  // Top of what hangs under the screen, below the grab bar.
  float underTop = -geom_.height * 0.5f - 34 * mpp;
  float underZ = dist * 0.004f;
  {
    size(controlsH_);
    float bottom = controlsBelow_ ? underTop - boxH : overBottom;
    float y = bottom - margin * mpp + cpl.height * 0.5f;
    float z = controlsBelow_ ? underZ : curveLift(cpl.width * 0.5f) + dist * 0.012f;
    cpl.pose = geom_.pose * Pose{{0, y, z}, {}};
    cpl.sharedOffset = {-cpl.width * 0.5f, -(y + cpl.height * 0.5f)};
    if (controlsBelow_) underTop = bottom - 12 * mpp;
  }
  Pose cl = geom_.pose.inverse() * Pose{cpl.pose.position, {}};
  // Top of the visible controls box, screen-local.
  // From the box as laid out (shorter for a live picture).
  float boxTop = ui_->controlsBox()->frame.h > 0 ? ui_->controlsBox()->frame.y : margin + PlayerUI::kPreviewHeadroom;
  float controlsTop = cl.position.y + (ui_->controls.height * 0.5f - boxTop) * mpp;
  controlsTop_ = controlsTop;
  // Quick bar: just under the screen (and the controls, when they are
  // under it too).
  {
    PanelPlacement& q = quickH_->pl;
    size(quickH_);
    float y = underTop - q.height * 0.5f + margin * mpp;
    float z = underZ;
    q.pose = geom_.pose * Pose{{0, y, z}, {}};
    q.sharedOffset = {-q.width * 0.5f, -(y + q.height * 0.5f)};
  }
  // Picker: above the right end of the controls; the environment picker
  // above the middle of the quick bar.
  {
    PanelPlacement& pk = pickerH_->pl;
    size(pickerH_);
    auto& p = ui_->picker;
    float boxRight = (ui_->controls.width * 0.5f - margin) * mpp;
    float x = boxRight - (p.width * 0.5f - margin) * mpp;
    float y = controlsTop + (12 - margin) * mpp + pk.height * 0.5f;
    float z = cl.position.z + curveLift(std::fabs(x) + pk.width * 0.5f) * 0.5f + dist * 0.008f;
    if (ui_->pickerKind() == PlayerUI::Picker::Environment) {
      const PanelPlacement& q = quickH_->pl;
      Vec3 qc = geom_.pose.inverseTransform(q.pose.position);
      float quickTop = qc.y + (ui_->quickBox()->frame.y - ui_->quickBar.height * 0.5f) * -mpp;
      x = 0;
      y = quickTop + (8 - margin) * mpp + pk.height * 0.5f;
      z = curveLift(pk.width * 0.5f) + dist * 0.02f;
    }
    pk.pose = geom_.pose * Pose{{x, y, z}, {}};
    pk.sharedOffset = {x - pk.width * 0.5f, -(y + pk.height * 0.5f)};
  }
  // Up Next: lower right of the picture, lifted over the controls while
  // they show.
  {
    PanelPlacement& u = upNextH_->pl;
    size(upNextH_);
    float x = geom_.width * 0.5f - u.width * 0.5f - geom_.width * 0.03f + margin * mpp;
    float low = -geom_.height * 0.5f + geom_.height * 0.06f;
    float high = std::max(low, controlsTop + 14 * mpp);
    float bottom = lerpf(low, high, ui::ease::outCubic(controlsFade_));
    float y = bottom - margin * mpp + u.height * 0.5f;
    float z = curveLift(std::fabs(x) + u.width * 0.5f) + dist * 0.014f;
    u.pose = geom_.pose * Pose{{x, y, z}, {}};
    u.sharedOffset = {x - u.width * 0.5f, -(y + u.height * 0.5f)};
  }

  // Comments: beside the screen on the right, or over its right part when
  // beside would be too far off to the side (fitSidePanel). They hang on
  // the screen's geometry, so they move with every grab, resize, preset,
  // recenter and glide.
#if MANATEE_YOUTUBE
  {
    PanelPlacement& c = commentsH_->pl;
    Vec2 px{float(comments_->panel.width), float(comments_->panel.height)};
    float overBottom = controlsTop + 16 * mpp;
    float sideMpp = dist * std::tan(radians(1.0f)) / kPxPerDegree;
    SidePanelFit fit = fitSidePanel(geom_, anchors_.anchor().position, px, sideMpp, commentsOver_, overBottom);
    if (fit.over != commentsOver_ && comments_->isOpen())
      LOGI("comments: %s the screen (%.0f degrees)", fit.over ? "over" : "beside", fit.besideAngle);
    commentsOver_ = fit.over;
    comments_->setSeeThrough(fit.over);
    c.pose = fit.pose;
    c.width = fit.width;
    c.height = fit.height;
    c.metersPerPx = fit.metersPerPx;
    Vec3 local = geom_.pose.inverseTransform(fit.pose.position);
    c.sharedOffset = {local.x - fit.width * 0.5f, -(local.y + fit.height * 0.5f)};
  }
#endif

  // Hand dock: lower left, under the screen, clear of the quick bar (and
  // of the controls when they hang there too).
  float quickHalf = ui_->quickBox() ? ui_->quickBox()->frame.w * 0.5f * mpp : 0;
  if (controlsBelow_ && controlsH_->shown) quickHalf = std::max(quickHalf, boxW * 0.5f);
  float underClear = quickH_->shown ? quickHalf + 24 * mpp : 0;
  // The panels under the lower corners keep their angular size where they
  // are: a big flat screen's corners lie much further off than its middle.
  auto cornerMpp = [&](float side) {
    float d = length(geom_.point(side * geom_.width * 0.5f, -geom_.height * 0.5f) - head_.position);
    return std::max(d, 0.4f) * std::tan(radians(1.0f)) / kPanelPxPerDegree;
  };
  // A panel centred at arc length x along the bottom: on the surface (a
  // little in front of it) and turned toward the head. A flat panel
  // placed at x on a curved screen would float off its end.
  Vec3 headLocal = geom_.pose.inverseTransform(head_.position);
  auto underPose = [&](float x, float y) {
    Vec3 p{x, y, underZ};
    if (!geom_.flat()) {
      float th = x / geom_.radius, r = geom_.radius - underZ;
      p = {r * std::sin(th), y, geom_.radius - r * std::cos(th)};
    }
    float yaw = std::atan2(headLocal.x - p.x, headLocal.z - p.z);
    return geom_.pose * Pose{p, Quat::axisAngle({0, 1, 0}, yaw)};
  };
  {
    PanelPlacement& d = dockH_->pl;
    float m = cornerMpp(-1);
    sizeAt(dockH_, m);
    float boxHalf = d.width * 0.5f - margin * m;
    float x = -underCornerEdge(geom_.width, 2 * boxHalf, underClear) + boxHalf;
    float y = underTop - d.height * 0.5f + margin * m;
    d.pose = underPose(x, y);
    d.sharedOffset = {x - d.width * 0.5f, -(y + d.height * 0.5f)};
  }
  // Quit (overlay mode): lower right, the dock's mirror image: flush with
  // the right edge, pushed out by the same rule. Its box keeps to the
  // right of its panel.
  float quitBottom = underTop;
  if (quitH_) {
    PanelPlacement& q = quitH_->pl;
    float m = cornerMpp(1);
    sizeAt(quitH_, m);
    float boxW = ui_->quitBox()->frame.w > 0 ? ui_->quitBox()->frame.w * m : (q.width - 2 * margin * m);
    float right = underCornerEdge(geom_.width, boxW, underClear);
    float x = right + margin * m - q.width * 0.5f;
    float y = underTop - q.height * 0.5f + margin * m;
    q.pose = underPose(x, y);
    q.sharedOffset = {x - q.width * 0.5f, -(y + q.height * 0.5f)};
    if (quitH_->shown) quitBottom = y - q.height * 0.5f + margin * m - 12 * m;
  }
  // Tracking badge: lower right, mirrored; under Quit when that shows.
  {
    PanelPlacement& b = badgeH_->pl;
    float m = cornerMpp(1);
    sizeAt(badgeH_, m);
    float boxHalf = b.width * 0.5f - margin * m;
    float x = underCornerEdge(geom_.width, 2 * boxHalf, underClear) - boxHalf;
    float y = quitBottom - b.height * 0.5f + margin * m;
    b.pose = underPose(x, y);
    b.sharedOffset = {x - b.width * 0.5f, -(y + b.height * 0.5f)};
  }

  // Notice: over the top of the picture, in the middle.
  {
    PanelPlacement& n = noticeH_->pl;
    size(noticeH_);
    float y = geom_.height * 0.5f - geom_.height * 0.08f - n.height * 0.5f + margin * mpp;
    n.pose = geom_.pose * Pose{{0, y, curveLift(n.width * 0.5f) + dist * 0.016f}, {}};
    n.sharedOffset = {-n.width * 0.5f, -(y + n.height * 0.5f)};
  }

  // Subtitles of a video all around: where the picture's bottom would be,
  // moved by the subtitle picker's Position, above the controls.
  if (subtitlesH_) {
    PanelPlacement& s = subtitlesH_->pl;
    size(subtitlesH_);
    float low = -geom_.height * 0.5f + geom_.height * (0.03f + float(100 - subPosUser_) / 100.f);
    float bottom = lerpf(low, std::max(low, controlsTop + 14 * mpp), ui::ease::outCubic(controlsFade_));
    float y = bottom - margin * mpp + s.height * 0.5f;
    s.pose = geom_.pose * Pose{{0, y, dist * 0.004f}, {}};
    s.sharedOffset = {-s.width * 0.5f, -(y + s.height * 0.5f)};
    subtitlesH_->shown = sphere() && ui_->subtitles.root.visible;
    subtitlesH_->focusable = false;
    subtitlesH_->interactive = false;
  }

  // Which panels show, take focus and take pointer hits.
  bool play = mode_ == Mode::Play;
  float fade = controlsFade_.value;
  bool picker = ui_->pickerKind() != PlayerUI::Picker::None;
  controlsH_->shown = play && fade > 0.002f;
  controlsH_->focusable = play;
  controlsH_->interactive = play && fade > 0.5f;
  quickH_->shown = fade > 0.002f;
  quickH_->focusable = play || quickShown_;
  quickH_->interactive = fade > 0.5f;
  // The environment picker opens from the quick bar, while browsing too.
  bool pickerHere = picker && (play || ui_->pickerKind() == PlayerUI::Picker::Environment);
  pickerH_->shown = pickerHere && fade > 0.002f;
  pickerH_->focusable = pickerHere;
  pickerH_->interactive = pickerHere && fade > 0.5f;
  upNextH_->shown = play && upNextFade_.value > 0.002f;
  upNextH_->focusable = play && upNextShown_;
  upNextH_->interactive = play && upNextFade_.value > 0.5f;
  dockH_->shown = dockFade_.value > 0.002f;
  dockH_->focusable = false;
  dockH_->interactive = dockFade_.value > 0.5f;
  if (quitH_) {
    quitH_->shown = dockH_->shown;
    quitH_->focusable = false;
    quitH_->interactive = dockH_->interactive;
  }
  badgeH_->shown = badgeFade_.value > 0.002f;
  badgeH_->focusable = false;
  badgeH_->interactive = badgeFade_.value > 0.5f;
#if MANATEE_YOUTUBE
  bool comments = play && comments_->isOpen();
  commentsH_->shown = play && commentsFade_.value > 0.002f;
  commentsH_->focusable = comments;
  commentsH_->interactive = comments && commentsFade_.value > 0.5f;
#endif
  noticeH_->shown = noticeFade_.value > 0.002f;
  noticeH_->focusable = false;
  noticeH_->interactive = false;
}

void App::updateFocusScopes() {
  std::vector<ui::FocusScope> scopes;
  if (mode_ == Mode::Browse) {
    if (ui::Node* root = browser_->focusRoot()) {
      // Browser pixels map onto the screen: (0,0) at its top-left corner.
      float scale = geom_.width / float(browse::Browser::kWidth);
      scopes.push_back({root, {-geom_.width * 0.5f, -geom_.height * 0.5f}, scale, false});
    }
  }
  panels_.addScopes(scopes);
  focus_.setScopes(std::move(scopes));
}

bool App::renderSurfaces() {
  bool drawn = false;
  videoDraw_ = {};
  if (marks_) marks_->poll();
  if (screenSurface_ && (video_->frameReady() || forceVideoRender_)) {
    const RenderTarget& t = screenSurface_->begin();
    if (wholeFrame_.width() > 0) {
      // The left eye's part only. Both are sRGB textures, so the colours
      // pass as they are.
      video_->render(wholeFrame_);
      PixelRect r = eyePixels(layout_.layout, 0, wholeFrame_.width(), wholeFrame_.height());
      glBindFramebuffer(GL_READ_FRAMEBUFFER, wholeFrame_.fbo());
      glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.fbo());
      glDisable(GL_SCISSOR_TEST);
      glBlitFramebuffer(r.x, r.y, r.x + r.w, r.y + r.h, 0, 0, t.width(), t.height(), GL_COLOR_BUFFER_BIT, GL_LINEAR);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
    } else {
      video_->render(t);
    }
    forceVideoRender_ = false;
    videoRendered_ = true;
    const PlayerState& st = video_->state();
    if (st.loaded && st.videoWidth > 0) videoFrameShown_ = true;
    tintPass_.apply(t, tint());
    if (frameLogOn()) {
      if (!marks_) marks_ = std::make_unique<MarkReader>();
      videoDraw_.drawn = true;
      videoDraw_.image = screenSurface_->imageIndex();
      videoDraw_.position = st.position;
      videoDraw_.late = video_->lastLatenessMs();
      videoDraw_.seq = ++videoDraws_;
      marks_->issue(t, videoDraw_.seq);
    }
    screenSurface_->end();
    drawn = true;
  }
  // Make the blurred world behind again where it changed.
  if (mode_ != Mode::Play && browserSurface_)
    checkBackdrop(browserSurface_.get(), geom_.pose, browser_->panel.root.dirty);
  for (auto& h : panels_.all())
    if (h->shown && h->surface) checkBackdrop(h.get(), h->pl.pose, h->panel->root.dirty);
  if (mode_ != Mode::Play && browserSurface_ && browser_->panel.root.dirty) {
    Pose pose = geom_.flat() ? geom_.pose : geom_.pose * Pose{{0, 0, geom_.radius}, {}};
    setBackdropFor(browserSurface_.get(), browserSurface_->width, browserSurface_->height,
                   behindFor(pose, geom_.width, geom_.height, geom_.flat() ? 0 : geom_.radius, false));
    const RenderTarget& t = browserSurface_->begin();
    t.bind();
    gl::enableSrgbWrite(true);
    browser_->panel.render(painter_);
    gl::enableSrgbWrite(false);
    tintPass_.apply(t, tint());
    browserSurface_->end();
    drawn = true;
  }
  Vec3 tn = tint();
  auto before = [&](HostedPanel& h) {
    setBackdropFor(&h, h.panel->width, h.panel->height,
                   behindFor(h.pl.pose, h.pl.width, h.pl.height, 0, mode_ == Mode::Play && !sphere()));
  };
  drawn |= panels_.render(painter_, [&](const RenderTarget& t) { tintPass_.apply(t, tn); }, before);
  ui::setBackdrop({});
  return drawn;
}

BehindView App::behindFor(const Pose& pose, float width, float height, float radius, bool occluded) const {
  BehindView v;
  v.pose = pose;
  v.width = width;
  v.height = height;
  v.radius = radius;
  v.eye = head_.position;
  v.panorama = scene_.panorama;
  v.panoramaWidth = pano_.width();
  v.level = scene_.panoramaLevel;
  v.toPano = (scene_.room.orientation * Quat::axisAngle({0, 1, 0}, scene_.panoramaYaw)).conjugate();
  v.passthrough = scene_.passthrough;
  if (occluded) {
    v.occluder = true;
    v.occluderPose = geom_.pose;
    v.occluderWidth = geom_.width;
    v.occluderHeight = geom_.height;
  }
  return v;
}

void App::checkBackdrop(const void* key, const Pose& pose, bool& dirty) {
  // A picture this soft changes little with small moves: make it again
  // after a few centimetres or a step in the light.
  BackdropKey k;
  k.panorama = scene_.panorama;
  k.level = std::round(scene_.panoramaLevel * 20) / 20;
  k.passthrough = std::round(scene_.passthrough * 20) / 20;
  k.eye = head_.position;
  k.at = pose.position;
  k.turn = pose.orientation;
  k.play = mode_ == Mode::Play && !sphere();
  auto it = backdropKeys_.find(key);
  if (it != backdropKeys_.end()) {
    const BackdropKey& o = it->second;
    bool same = o.panorama == k.panorama && o.level == k.level && o.passthrough == k.passthrough &&
                o.play == k.play && length(o.eye - k.eye) < 0.03f && length(o.at - k.at) < 0.03f &&
                std::fabs(o.turn.x * k.turn.x + o.turn.y * k.turn.y + o.turn.z * k.turn.z + o.turn.w * k.turn.w) > 0.9998f;
    if (same) return;
  }
  backdropKeys_[key] = k;
  dirty = true;
}

void App::setBackdropFor(const void* key, int w, int h, const BehindView& v) {
  int bw = std::max(8, w / 12), bh = std::max(8, h / 12);
  unsigned tex = backdropPass_.render(key, bw, bh, v);
  ui::setBackdrop({tex, Vec2{float(w), float(h)}});
}

App::GrabBar App::grabBar() const {
  float dist = std::max(length(geom_.pose.position - head_.position), 0.4f);
  GrabBar b;
  b.thick = dist * 0.0045f;
  b.halfLength = std::max(geom_.width * 0.1f, dist * 0.06f);
  b.y = -geom_.height * 0.5f - dist * 0.009f;
  b.reach = dist * 0.012f;
  return b;
}

bool App::onGrabBar(Vec2 local) const {
  GrabBar b = grabBar();
  return std::fabs(local.x) <= b.halfLength + b.reach && local.y < -geom_.height * 0.5f &&
         std::fabs(local.y - b.y) <= b.reach;
}

void App::presented() {
  if (videoRendered_) video_->reportPresented();
  videoRendered_ = false;
}

bool App::needsFrames() const { return animating_; }

void App::buildScene() {
  scene_.layers.clear();
  scene_.overlay.clear();
  scene_.haptics = std::move(haptics_);
  haptics_.clear();

  Surface* screen = mode_ == Mode::Play ? screenSurface_.get() : browserSurface_.get();
  bool sampled = mode_ == Mode::Play ? screenSampled_ : browserSampled_;
  const bool around = sphere();
  scene_.sphere = around ? screen : nullptr;
  scene_.sphereLayout = layout_.layout;
  scene_.sphereTurn = sphereView_.turn();
  if (screen && !around) {
    Layer l;
    l.surface = screen;
    l.width = geom_.width;
    l.height = geom_.height;
    // Pages that show the world behind them blend; video never does.
    l.blend = mode_ != Mode::Play;
    l.screen = true;
    // Two pictures in the surface: each eye its own.
    if (mode_ == Mode::Play && immersive_) l.layout = layout_.layout;
    if (geom_.flat()) {
      l.shape = Layer::Shape::Quad;
      l.pose = geom_.pose;
    } else {
      l.shape = Layer::Shape::Cylinder;
      // Cylinder layers are posed at the axis, viewing toward -Z.
      l.pose = geom_.pose * Pose{{0, 0, geom_.radius}, {}};
      l.radius = geom_.radius;
      l.inProjection = sampled;
    }
    scene_.layers.push_back(l);
  }
  panels_.addLayers(scene_.layers);

  // The environment: the panorama at its own brightness, lower while a
  // film plays (with dimming on), faded on a switch.
  const EnvironmentInfo& shown = findEnvironment(envs_, envShownId_);
  scene_.panorama = pano_.texture();
  scene_.panoramaYaw = shown.yaw;
  scene_.panoramaLevel = envFade_.value * shown.dim * (envDim_ ? lerpf(kPlayDim, 1, ambient_.value) : 1.f);
  scene_.passthrough = passthrough_.value;
  // Nothing shows through a video all around, nor past the edge of a 180
  // degree one.
  if (around) scene_.panoramaLevel = scene_.passthrough = 0;
  scene_.backgroundDim = backgroundDim_;
  scene_.room = anchors_.room();
  scene_.shown = focusFade_.value();

  // Corner handles and the grab bar, in the look of SteamVR's own panels:
  // a thin rounded bracket just outside each corner (resize), a thin arc
  // a little further out (turn), and a pill centred under the screen
  // (move). At rest they are grey and partly clear; under the ray one
  // grows a little and turns solid white. They fade in while a pointer is
  // on the screen and out after it rests.
  if (handleFade_.value > 0.001f) {
    float handleAlpha = ui::ease::inOutCubic(handleFade_.value);
    float dist = std::max(length(geom_.pose.position - head_.position), 0.4f);
    float thick = dist * 0.0055f;
    float zone = geom_.cornerZone();
    float arm = zone * 0.85f;
    float gap = thick * 1.6f;
    bool resizing = manipPointer_ >= 0 && manip_.mode() == ScreenManipulator::Mode::Resize;
    bool turning = manipPointer_ >= 0 && manip_.mode() == ScreenManipulator::Mode::Rotate;
    bool busy = manipPointer_ >= 0;
    auto look = [&](float hot, float rest) {
      return mix(kHandleRest, Color::hex(0xFFFFFFFF), hot).withAlpha(handleAlpha * lerpf(rest, 1.f, hot));
    };
    for (int c = 0; c < 4; ++c) {
      float sx = (c == 1 || c == 2) ? 1.f : -1.f;
      float sy = (c == 0 || c == 1) ? 1.f : -1.f;
      float x = sx * geom_.width * 0.5f, y = sy * geom_.height * 0.5f;
      float hot = cornerHot_[c].value;
      Color col = look(hot, (resizing || turning) && hot < 0.5f ? 0.25f : kHandleRestAlpha);
      float t = thick * (1 + 0.4f * hot);
      float len = arm * (1 + 0.15f * hot);
      // The bracket's bend: a quarter circle round the corner.
      float bend = std::min(len * 0.3f, zone * 0.25f);
      Quat q = geom_.pose.orientation;
      if (!geom_.flat()) q = q * Quat::axisAngle({0, 1, 0}, -x / geom_.radius);
      Vec3 base = geom_.point(x, y) + geom_.normal(x) * (dist * 0.002f);
      auto add = [&](Vec2 off, Vec2 size) {
        OverlayShape s;
        s.kind = OverlayShape::Kind::RoundRect;
        s.pose = {base + q.rotate({off.x, off.y, 0}), q};
        s.size = size;
        s.radius = t * 0.5f;
        s.color = col;
        s.group = c;
        scene_.overlay.push_back(s);
      };
      // The bracket's line runs `gap` outside both edges; the arms run
      // inward from the bend, which keeps its place as a hot handle
      // grows. All in one plane: one card in XR, one overlay in overlay
      // mode.
      float g = gap + t * 0.5f;
      float straight = len - bend;
      add({sx * (g - bend - straight * 0.5f), sy * g}, {straight + t * 0.5f, t});
      add({sx * g, sy * (g - bend - straight * 0.5f)}, {t, straight + t * 0.5f});
      {
        OverlayShape s;
        s.kind = OverlayShape::Kind::Arc;
        float diag = std::atan2(sy, sx);
        s.pose = {base + q.rotate({sx * (g - bend), sy * (g - bend), 0}), q * Quat::axisAngle({0, 0, 1}, diag)};
        s.radius = bend;
        s.width = t;
        s.aperture = radians(45);
        s.color = col;
        s.group = c;
        scene_.overlay.push_back(s);
      }
      // The turn handle: a thin arc about the corner, in the middle of the
      // turn zone. It shows only when the ray comes near the corner (on
      // the bracket or the arc) and grows on the arc itself.
      float ring = ringHot_[c].value;
      float near = std::max(hot, ring);
      if (near > 0.01f) {
        Color rc = look(ring, kHandleRestAlpha);
        rc = rc.withAlpha(near);
        OverlayShape s;
        s.kind = OverlayShape::Kind::Arc;
        // Local +X points out of the corner, along the diagonal.
        float diag = std::atan2(sy, sx);
        s.pose = {base, q * Quat::axisAngle({0, 0, 1}, diag)};
        s.radius = zone * (ScreenGeometry::kResizeOut + ScreenGeometry::kRotateOut) * 0.5f;
        s.width = thick * (1 + 0.4f * ring);
        s.aperture = radians(34);
        s.color = rc;
        s.group = kRingGroup + c;  // a card of its own
        scene_.overlay.push_back(s);
      }
    }
    // The grab bar.
    GrabBar b = grabBar();
    float hot = barHot_.value;
    OverlayShape s;
    s.kind = OverlayShape::Kind::RoundRect;
    s.pose = {geom_.point(0, b.y) + geom_.normal(0) * (dist * 0.002f), geom_.pose.orientation};
    s.size = {b.halfLength * 2 * (1 + 0.1f * hot), b.thick * (1 + 0.5f * hot)};
    s.radius = s.size.y * 0.5f;
    s.color = look(hot, busy && hot < 0.5f ? 0.25f : kHandleRestAlpha);
    s.group = kGrabBarGroup;
    scene_.overlay.push_back(s);
  }

  // Rays and cursors.
  for (auto& p : pointers_) {
    if (!p.active()) continue;
    double idle = time_ - p.lastMove;
    float a = idle < kCursorIdle ? 1.f : clampf(float(1 - (idle - kCursorIdle) / 0.4), 0, 1);
    if (p.selectDown) a = 1;
    // Overlay mode: the laser is Manatee's own and shows while the hand
    // points at it, as SteamVR's would; the front end fades it.
    if (dimAvailable_) a = 1;
    a *= clampf(p.shown, 0, 1);
    if (a <= 0.001f) continue;
    int id = int(&p - pointers_);
    Vec3 end = p.hasHit ? p.hitPoint : p.origin + p.dir * 1.2f;
    if (p.drawRay && !dimAvailable_) {
      OverlayShape r;
      r.kind = OverlayShape::Kind::Ray;
      r.a = p.origin + p.dir * 0.03f;
      r.b = end;
      r.width = 0.0035f;
      r.color = Color::hex(0xF4F5F7FF).withAlpha(0.5f * a);
      r.group = kRayGroup + id * kRaySegments;
      scene_.overlay.push_back(r);
    } else if (p.drawRay) {
      // Overlay mode: Manatee's own laser, a little thicker and brighter
      // than the standalone ray. It starts 8 cm past the controller and
      // fades in over the next 20 cm, so nothing is drawn at the hand or
      // near the eyes. In a few pieces: each faces the eye on its own,
      // which keeps a long beam from warping when it passes near the head.
      float len = dot(end - p.origin, p.dir);
      const float stops[kRaySegments + 1] = {0.08f, 0.14f, 0.20f, 0.28f, 0.5f, 1.0f};
      const float fade[kRaySegments] = {0.15f, 0.4f, 0.7f, 1.f, 1.f};
      for (int sgi = 0; sgi < kRaySegments; ++sgi) {
        // The last two stops are fractions of what is left after 28 cm.
        auto at = [&](int k) {
          return k < 4 ? stops[k] : stops[3] + (len - stops[3]) * stops[k];
        };
        float t0 = at(sgi), t1 = std::min(at(sgi + 1), len);
        if (t1 - t0 < 0.005f) continue;
        OverlayShape r;
        r.kind = OverlayShape::Kind::Ray;
        r.a = p.origin + p.dir * t0;
        r.b = p.origin + p.dir * t1;
        r.width = 0.006f;
        r.color = Color::hex(0xF4F5F7FF).withAlpha(0.7f * fade[sgi] * a);
        r.group = kRayGroup + id * kRaySegments + sgi;
        scene_.overlay.push_back(r);
      }
    }
    if (p.hasHit) {
      OverlayShape d;
      d.kind = OverlayShape::Kind::Disc;
      float radius = std::max(p.hitT, 0.3f) * (p.selectDown ? 0.0065f : 0.0085f);
      Vec3 n = p.hitNormal;
      d.pose = {p.hitPoint + n * (std::max(p.hitT, 0.3f) * 0.004f), lookRotation(-n, std::fabs(n.y) > 0.9f ? Vec3{0, 0, -1} : Vec3{0, 1, 0})};
      d.size = {radius * 2, radius * 2};
      d.color = Color::hex(0xF4F5F7FF).withAlpha(a);
      d.group = kCursorGroup + id;
      scene_.overlay.push_back(d);
    }
  }

  // Everything was placed in the app's world; the runtime's differs by the
  // tracking offset.
  if (length(offset_) > 0) {
    for (Layer& l : scene_.layers) l.pose.position += offset_;
    for (OverlayShape& o : scene_.overlay) {
      o.pose.position += offset_;
      o.a += offset_;
      o.b += offset_;
    }
    scene_.room.position += offset_;
  }
}

}  // namespace mt
