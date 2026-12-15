// Desktop front end: a window showing the scene from a virtual head, with
// the mouse as a controller ray and keyboard or gamepad as stick and
// buttons. With --headless it renders offscreen through EGL instead, for
// scripted runs and screenshots.
#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "app/script.h"
#include "input/tracking_sim.h"
#include "core/log.h"
#include "core/paths.h"
#include "gfx/png_writer.h"
#include "gfx/scene_renderer.h"
#include "platform/egl_context.h"
#include "platform/frontend.h"

namespace mt {

namespace {

// Plain texture surface with a mip chain, so the scene view does not
// shimmer when a 4K video is drawn small.
class DesktopSurface : public Surface {
 public:
  DesktopSurface(int w, int h) {
    width = w;
    height = h;
    int levels = 1;
    for (int s = std::max(w, h); s > 1; s >>= 1) ++levels;
    glGenTextures(1, &tex_);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexStorage2D(GL_TEXTURE_2D, levels, GL_SRGB8_ALPHA8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    rt_.wrap(tex_, w, h);
  }
  ~DesktopSurface() override {
    rt_.destroy();
    glDeleteTextures(1, &tex_);
  }
  const RenderTarget& begin() override { return rt_; }
  void end() override {
    glBindTexture(GL_TEXTURE_2D, tex_);
    glGenerateMipmap(GL_TEXTURE_2D);
  }
  GLuint sampleTexture() const override { return tex_; }

 private:
  GLuint tex_ = 0;
  RenderTarget rt_;
};

constexpr float kFovY = 55.0f;  // degrees, virtual head

class DesktopFrontend : public SurfaceFactory, public ScriptHost {
 public:
  explicit DesktopFrontend(const FrontendOptions& o) : opts_(o) {}

  int run();

  std::unique_ptr<Surface> createSurface(int w, int h, bool, const char*) override {
    return std::make_unique<DesktopSurface>(w, h);
  }
  bool supportsCylinderLayers() const override { return false; }
  bool supportsPassthrough() const override { return !opts_.noPassthrough; }
  // MANATEE_OVERLAY_UI=1: the overlay mode's controls (background dim,
  // the dock on every page, Quit), to look at them without SteamVR. No
  // dim is drawn.
  bool supportsBackgroundDim() const override {
    const char* e = std::getenv("MANATEE_OVERLAY_UI");
    return e && *e && std::strcmp(e, "0") != 0;
  }
  // The overlay shows one flat picture to both eyes.
  bool supportsImmersive() const override { return !supportsBackgroundDim(); }

  // ScriptHost
  void scriptPoint(float nx, float ny) override {
    mouse_ = {nx * float(width_), ny * float(height_)};
    mouseInside_ = true;
    inputChanged_ = true;
  }
  void scriptButton(bool grab, bool down) override {
    (grab ? grabDown_ : selectDown_) = down;
    inputChanged_ = true;
  }
  void scriptKey(NavKey k) override { keys_.push_back(k); }
  void scriptWheel(float n) override { wheel_ += n; }
  void scriptStick(float x, float y) override { scriptStick_ = {x, y}; }
  void scriptHead(float yaw, float pitch) override {
    yaw_ = radians(yaw);
    pitch_ = radians(pitch);
    inputChanged_ = true;
  }
  void scriptScreenshot(const std::string& path) override { shotPath_ = path; }
  void scriptText(const std::string& t) override {
    text_ += t;
    inputChanged_ = true;
  }
  void scriptPerf(bool start) override;
  void scriptQuit() override { app_->requestQuit(); }
  void scriptFault(const std::vector<std::string>& a) override;
  void scriptSession(const std::string& state) override;
  void scriptPointerSource(PointerSource s) override {
    pointerSource_ = s;
    inputChanged_ = true;
  }
  void scriptPointerStick(float x, float y) override {
    pointerStick_ = {x, y};
    inputChanged_ = true;
  }
  void scriptJitter(float deg) override { jitter_ = deg; }
  void scriptEye(int eye) override { eye_ = eye; }
  App& scriptApp() override { return *app_; }

 private:
  float jitter_ = 0;
  int eye_ = 0;  // whose picture shows in 3D video
  uint32_t noise_ = 12345;
  bool initWindow();
  bool initHeadless();
  void ensureTargets();
  void pollSdl(double timeoutSeconds);
  void handleEvent(const SDL_Event& e);
  InputFrame buildInput(double now, float dt);
  void renderScene();
  void wake();

  FrontendOptions opts_;
  std::unique_ptr<App> app_ = std::make_unique<App>();
  SceneRenderer renderer_;
  TrackingSim sim_;
  TrackingSim::Out simOut_;
  bool pendingLoss_ = false;
  PointerSource pointerSource_ = PointerSource::Mouse;
  Vec2 pointerStick_;
  bool startApp(const ResumeState& resume);
  double lastNow_ = 0;
  void loseSession();
  ScriptRunner script_;
  SDL_Window* window_ = nullptr;
  SDL_GLContext glctx_ = nullptr;
  EglContext egl_;
  int width_ = 0, height_ = 0;
  RenderTarget sceneRT_, displayRT_;

  // Virtual head and devices
  float yaw_ = 0, pitch_ = 0;
  Vec2 mouse_{-1, -1};
  bool mouseInside_ = false;
  bool selectDown_ = false, grabDown_ = false, lookDrag_ = false;
  bool keyGrab_ = false, keyPush_ = false, keyPull_ = false;
  float wheel_ = 0;
  Vec2 navStick_, rightStick_, scriptStick_;
  std::vector<NavKey> keys_;
  bool inputChanged_ = true;
  bool userActive_ = false;
  std::string shotPath_;
  std::string text_;      // typed this frame
  bool textMode_ = false; // a text field has the keyboard

  // Frame timing for scripts: work per frame (update, drawing, GPU finish)
  // and time between presented frames.
  bool perf_ = false;
  std::vector<double> perfWork_, perfInterval_, perfUpdate_;
  double perfLastFrame_ = -1;

  // Headless wakeups
  std::mutex wakeMutex_;
  std::condition_variable wakeCv_;
  bool woken_ = false;
};

void DesktopFrontend::wake() {
  if (opts_.headless) {
    std::lock_guard<std::mutex> lock(wakeMutex_);
    woken_ = true;
    wakeCv_.notify_one();
  } else {
    SDL_Event e{};
    e.type = SDL_EVENT_USER;
    SDL_PushEvent(&e);
  }
}

bool DesktopFrontend::initWindow() {
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
    LOGE("SDL_Init: %s", SDL_GetError());
    return false;
  }
  if (opts_.gles) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
  } else {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
  }
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
  window_ = SDL_CreateWindow("Manatee", opts_.width, opts_.height,
                             SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!window_) {
    LOGE("SDL_CreateWindow: %s", SDL_GetError());
    return false;
  }
  glctx_ = SDL_GL_CreateContext(window_);
  if (!glctx_) {
    LOGE("SDL_GL_CreateContext: %s", SDL_GetError());
    return false;
  }
  SDL_GL_SetSwapInterval(1);
  SDL_HideCursor();
  return gl::load([](const char* n) { return reinterpret_cast<void*>(SDL_GL_GetProcAddress(n)); });
}

bool DesktopFrontend::initHeadless() {
  if (!egl_.create(opts_.gles)) return false;
  width_ = opts_.width;
  height_ = opts_.height;
  return gl::load(EglContext::getProc);
}

void DesktopFrontend::ensureTargets() {
  int w = width_, h = height_;
  if (window_) SDL_GetWindowSizeInPixels(window_, &w, &h);
  if (w == width_ && h == height_ && sceneRT_.valid()) return;
  width_ = std::max(w, 16);
  height_ = std::max(h, 16);
  sceneRT_.create(width_, height_, GL_SRGB8_ALPHA8);
  displayRT_.create(width_, height_, GL_RGBA8);
  inputChanged_ = true;
}

void DesktopFrontend::handleEvent(const SDL_Event& e) {
  switch (e.type) {
    case SDL_EVENT_QUIT: app_->requestQuit(); break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: inputChanged_ = true; break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: app_->setLifecycle(Lifecycle::Visible); break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_SHOWN: app_->setLifecycle(Lifecycle::Focused); inputChanged_ = true; break;
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_HIDDEN: app_->setLifecycle(Lifecycle::Hidden); break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE: mouseInside_ = false; inputChanged_ = true; break;
    case SDL_EVENT_MOUSE_MOTION: {
      float scale = SDL_GetWindowPixelDensity(window_);
      if (lookDrag_) {
        yaw_ -= radians(e.motion.xrel * 0.15f);
        pitch_ = clampf(pitch_ - radians(e.motion.yrel * 0.15f), radians(-85), radians(85));
      }
      mouse_ = {e.motion.x * scale, e.motion.y * scale};
      mouseInside_ = true;
      inputChanged_ = userActive_ = true;
      break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
      bool down = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
      if (e.button.button == SDL_BUTTON_LEFT) selectDown_ = down;
      if (e.button.button == SDL_BUTTON_MIDDLE) grabDown_ = down;
      if (e.button.button == SDL_BUTTON_RIGHT) lookDrag_ = down;
      inputChanged_ = userActive_ = true;
      break;
    }
    case SDL_EVENT_MOUSE_WHEEL:
      wheel_ += e.wheel.y;
      inputChanged_ = userActive_ = true;
      break;
    case SDL_EVENT_TEXT_INPUT:
      if (textMode_) {
        text_ += e.text.text;
        inputChanged_ = userActive_ = true;
      }
      break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
      bool down = e.type == SDL_EVENT_KEY_DOWN;
      SDL_Keycode k = e.key.key;
      // Typing into a text field: letters and space are text, backspace
      // erases; arrows, Enter and Esc still navigate.
      if (textMode_ && k != SDLK_UP && k != SDLK_DOWN && k != SDLK_LEFT && k != SDLK_RIGHT && k != SDLK_RETURN &&
          k != SDLK_KP_ENTER && k != SDLK_ESCAPE && k != SDLK_TAB && k != SDLK_F12 &&
          !(k == SDLK_Q && (e.key.mod & SDL_KMOD_CTRL))) {
        if (down && k == SDLK_BACKSPACE) text_ += '\b';
        inputChanged_ = userActive_ = true;
        break;
      }
      if (k == SDLK_G) keyGrab_ = down;
      if (k == SDLK_W) keyPush_ = down;
      if (k == SDLK_S) keyPull_ = down;
      inputChanged_ = userActive_ = true;
      if (!down) break;
      switch (k) {
        case SDLK_UP: keys_.push_back(NavKey::Up); break;
        case SDLK_DOWN: keys_.push_back(NavKey::Down); break;
        case SDLK_LEFT: keys_.push_back(NavKey::Left); break;
        case SDLK_RIGHT: keys_.push_back(NavKey::Right); break;
        case SDLK_RETURN: case SDLK_KP_ENTER: keys_.push_back(NavKey::Accept); break;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: keys_.push_back(NavKey::Back); break;
        case SDLK_TAB: case SDLK_M: if (!e.key.repeat) keys_.push_back(NavKey::Menu); break;
        case SDLK_R: if (!e.key.repeat) keys_.push_back(NavKey::Recenter); break;
        case SDLK_SPACE: if (!e.key.repeat) keys_.push_back(NavKey::PlayPause); break;
        case SDLK_T: if (!e.key.repeat) keys_.push_back(NavKey::RayTilt); break;
        case SDLK_Q:
          if (e.key.mod & SDL_KMOD_CTRL) app_->requestQuit();
          break;
        case SDLK_F12:
          shotPath_ = cacheDir() + "/screenshot.png";
          break;
        default: break;
      }
      break;
    }
    case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
      userActive_ = true;
      switch (e.gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: keys_.push_back(NavKey::Up); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: keys_.push_back(NavKey::Down); break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: keys_.push_back(NavKey::Left); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: keys_.push_back(NavKey::Right); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: keys_.push_back(NavKey::Accept); break;
        case SDL_GAMEPAD_BUTTON_EAST: keys_.push_back(NavKey::Back); break;
        case SDL_GAMEPAD_BUTTON_START: keys_.push_back(NavKey::Menu); break;
        case SDL_GAMEPAD_BUTTON_WEST: keys_.push_back(NavKey::PlayPause); break;
        case SDL_GAMEPAD_BUTTON_NORTH: keys_.push_back(NavKey::Recenter); break;
        default: break;
      }
      break;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
      float v = e.gaxis.value / 32767.0f;
      if (std::fabs(v) < 0.15f) v = 0;
      switch (e.gaxis.axis) {
        case SDL_GAMEPAD_AXIS_LEFTX: navStick_.x = v; break;
        case SDL_GAMEPAD_AXIS_LEFTY: navStick_.y = -v; break;
        case SDL_GAMEPAD_AXIS_RIGHTY: rightStick_.y = -v; break;
        default: break;
      }
      userActive_ = true;
      break;
    }
    default: break;
  }
}

void DesktopFrontend::pollSdl(double timeout) {
  SDL_Event e;
  if (timeout > 0) {
    int ms = int(std::min(timeout, 1.0) * 1000.0);
    if (SDL_WaitEventTimeout(&e, std::max(ms, 1))) handleEvent(e);
  }
  while (SDL_PollEvent(&e)) handleEvent(e);
}

InputFrame DesktopFrontend::buildInput(double now, float dt) {
  InputFrame in;
  in.time = now;
  in.dt = dt;
  simOut_ = sim_.apply({{0, 0, 0}, Quat::yawPitch(yaw_, pitch_)}, now);
  in.head = simOut_.reported.pose;
  in.headOrientationValid = simOut_.reported.orientationValid;
  in.headPositionValid = simOut_.reported.positionValid;
  in.headOrientationTracked = simOut_.reported.orientationTracked;
  in.headPositionTracked = simOut_.reported.positionTracked;
  in.keys = std::move(keys_);
  keys_.clear();
  in.navStick = navStick_;
  in.text = std::move(text_);
  text_.clear();
  in.userActive = userActive_;
  userActive_ = false;

  PointerState p;
  p.id = 2;
  p.source = pointerSource_;
  p.active = mouseInside_ && !lookDrag_;
  float aspect = float(width_) / float(height_);
  float t = std::tan(radians(kFovY * 0.5f));
  float nx = 2.0f * mouse_.x / float(width_) - 1.0f;
  float ny = 1.0f - 2.0f * mouse_.y / float(height_);
  Vec3 local = normalize({nx * t * aspect, ny * t, -1});
  // The mouse looks out of the eye the scene is drawn from.
  const Pose& eye = simOut_.render;
  p.ray = {eye.position, normalize(eye.orientation.rotate(local))};
  if (jitter_ > 0) p.ray.dir = shake(p.ray.dir, jitter_, noise_);
  p.select = selectDown_;
  p.grab = grabDown_ || keyGrab_;
  p.stick = {pointerStick_.x, rightStick_.y + scriptStick_.y + pointerStick_.y + (keyPush_ ? 1.f : 0.f) -
                                  (keyPull_ ? 1.f : 0.f)};
  if (pointerStick_.x != 0 || pointerStick_.y != 0) in.navStickPointer = 2;
  if (in.navStick.x == 0 && in.navStick.y == 0 && !p.grab && !p.select) in.navStick = pointerStick_;
  p.push = wheel_;
  wheel_ = 0;
  p.drawRay = false;
  in.pointers.push_back(p);
  return in;
}

void DesktopFrontend::renderScene() {
  ensureTargets();
  float aspect = float(width_) / float(height_);
  float half = radians(kFovY * 0.5f);
  float halfX = std::atan(std::tan(half) * aspect);
  Pose head = simOut_.render;
  Mat4 proj = Mat4::projection(-halfX, halfX, half, -half, 0.05f, 200.0f);
  Mat4 view = Mat4::view(head);

  sceneRT_.bind();
  gl::enableSrgbWrite(true);
  renderer_.drawView(app_->scene(), view, proj, head.position, true, eye_);
  gl::enableSrgbWrite(false);

  displayRT_.bind();
  renderer_.encodeToDisplay(sceneRT_.texture());

  if (!shotPath_.empty()) {
    std::vector<uint8_t> px(size_t(width_) * height_ * 4), flipped(px.size());
    glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    for (int y = 0; y < height_; ++y)
      std::copy_n(&px[size_t(height_ - 1 - y) * width_ * 4], size_t(width_) * 4, &flipped[size_t(y) * width_ * 4]);
    if (writePng(shotPath_, width_, height_, flipped))
      LOGI("screenshot %s", shotPath_.c_str());
    else
      LOGE("could not write %s", shotPath_.c_str());
    shotPath_.clear();
  }

  if (window_) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, displayRT_.fbo());
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, width_, height_, 0, 0, width_, height_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    SDL_GL_SwapWindow(window_);
  } else {
    glFlush();
  }
}

int DesktopFrontend::run() {
  if (!(opts_.headless ? initHeadless() : initWindow())) return 1;
  ensureTargets();
  if (!renderer_.init()) return 1;
  renderer_.setSimulatePassthrough(true);
  if (!opts_.script.empty()) script_.parse(opts_.script);
  if (!startApp({})) return 1;

  using Clock = std::chrono::steady_clock;
  auto start = Clock::now();
  double last = 0;
  const double frame = 1.0 / 60.0;
  bool first = true;
  while (!app_->quitRequested() && !quitSignalled()) {
    double now = std::chrono::duration<double>(Clock::now() - start).count();
    bool busy = app_->needsFrames() || first || !shotPath_.empty();
    double timeout = busy ? 0 : std::min(script_.timeout(now), 1.0);
    if (opts_.headless) {
      if (timeout > 0) {
        std::unique_lock<std::mutex> lock(wakeMutex_);
        wakeCv_.wait_for(lock, std::chrono::duration<double>(timeout), [this] { return woken_; });
        woken_ = false;
      }
    } else {
      pollSdl(timeout);
    }
    now = std::chrono::duration<double>(Clock::now() - start).count();
    lastNow_ = now;
    float dt = first ? 0.f : float(now - last);
    last = now;

    script_.step(now, *this);
    if (pendingLoss_) {
      pendingLoss_ = false;
      loseSession();
      first = true;
      continue;
    }
    if (opts_.headless) mouseInside_ = mouseInside_ && mouse_.x >= 0;
    if (window_ && app_->wantsText() != textMode_) {
      textMode_ = app_->wantsText();
      if (textMode_)
        SDL_StartTextInput(window_);
      else
        SDL_StopTextInput(window_);
    }
    textMode_ = app_->wantsText();
    InputFrame in = buildInput(now, dt);
    bool changed = inputChanged_ || !in.keys.empty() || in.pointers[0].push != 0 || !in.text.empty();
    inputChanged_ = false;
    double workStart = std::chrono::duration<double>(Clock::now() - start).count();
    app_->update(in);
    double updateDone = std::chrono::duration<double>(Clock::now() - start).count();
    bool drawn = app_->renderSurfaces();
    if (drawn || changed || app_->needsFrames() || first || !shotPath_.empty()) {
      renderScene();
      app_->presented();
      if (perf_) {
        glFinish();
        double end = std::chrono::duration<double>(Clock::now() - start).count();
        perfWork_.push_back((end - workStart) * 1000.0);
        perfUpdate_.push_back((updateDone - workStart) * 1000.0);
        if (perfLastFrame_ >= 0) perfInterval_.push_back((end - perfLastFrame_) * 1000.0);
        perfLastFrame_ = end;
      }
      if (opts_.headless) {
        // Pace like a 60 Hz display.
        double used = std::chrono::duration<double>(Clock::now() - start).count() - now;
        if (used < frame && app_->needsFrames())
          std::this_thread::sleep_for(std::chrono::duration<double>(frame - used));
      }
    }
    first = false;
  }
  app_->shutdown();
  sceneRT_.destroy();
  displayRT_.destroy();
  if (window_) {
    SDL_GL_DestroyContext(glctx_);
    SDL_DestroyWindow(window_);
    SDL_Quit();
  }
  egl_.destroy();
  return 0;
}

bool DesktopFrontend::startApp(const ResumeState& resume) {
  AppOptions o = opts_.app;
  o.resume = resume;
  if (resume.valid()) o.media.clear();
  if (!opts_.headless)
    o.clipboard = [] {
      char* t = SDL_GetClipboardText();
      std::string s = t ? t : "";
      SDL_free(t);
      return s;
    };
  else if (const char* clip = std::getenv("MANATEE_CLIPBOARD"))
    o.clipboard = [text = std::string(clip)] { return text; };  // scripted runs
  auto proc = opts_.headless ? EglContext::getProc : [](const char* n) {
    return reinterpret_cast<void*>(SDL_GL_GetProcAddress(n));
  };
  return app_->init(o, this, proc, [this] { wake(); });
}

// As after XR_SESSION_STATE_LOSS_PENDING: save, tear the app down (decoder,
// surfaces, panels), make a new one and open what was playing, paused.
void DesktopFrontend::loseSession() {
  ResumeState r = app_->suspend();
  LOGI("session lost: %s at %.1f s", r.valid() ? "resuming" : "nothing playing", r.position);
  app_->shutdown();
  app_ = std::make_unique<App>();
  if (!startApp(r)) {
    LOGE("could not start again after the session was lost");
    app_->requestQuit();
  }
}

void DesktopFrontend::scriptSession(const std::string& state) {
  if (state == "lost")
    pendingLoss_ = true;
  else
    app_->setLifecycle(state == "hidden" ? Lifecycle::Hidden : state == "visible" ? Lifecycle::Visible : Lifecycle::Focused);
  inputChanged_ = true;
}

void DesktopFrontend::scriptFault(const std::vector<std::string>& a) {
  if (!a.empty() && !sim_.command(a, lastNow_)) LOGW("script: unknown fault %s", a[0].c_str());
  inputChanged_ = true;
}

void DesktopFrontend::scriptPerf(bool start) {
  if (start) {
    perf_ = true;
    perfWork_.clear();
    perfInterval_.clear();
    perfUpdate_.clear();
    perfLastFrame_ = -1;
    return;
  }
  perf_ = false;
  auto stats = [](std::vector<double> v, double& avg, double& p95, double& p99, double& mx) {
    avg = p95 = p99 = mx = 0;
    if (v.empty()) return;
    std::sort(v.begin(), v.end());
    for (double x : v) avg += x;
    avg /= double(v.size());
    p95 = v[std::min(v.size() - 1, size_t(v.size() * 0.95))];
    p99 = v[std::min(v.size() - 1, size_t(v.size() * 0.99))];
    mx = v.back();
  };
  double wa, w95, w99, wm, ua, u95, u99, um, ia, i95, i99, im;
  stats(perfWork_, wa, w95, w99, wm);
  stats(perfUpdate_, ua, u95, u99, um);
  stats(perfInterval_, ia, i95, i99, im);
  int over = 0;
  for (double x : perfInterval_) over += x > 1000.0 / 60.0 * 1.5;
  std::printf(
      "PERF frames=%zu work_ms avg=%.2f p95=%.2f p99=%.2f max=%.2f update_ms avg=%.2f p99=%.2f max=%.2f "
      "interval_ms avg=%.2f p95=%.2f p99=%.2f max=%.2f late=%d\n",
      perfWork_.size(), wa, w95, w99, wm, ua, u99, um, ia, i95, i99, im, over);
  std::fflush(stdout);
}

}  // namespace

int runDesktop(const FrontendOptions& opts) {
  DesktopFrontend fe(opts);
  return fe.run();
}

}  // namespace mt
