// SteamVR overlay front end. Manatee runs as an OpenVR overlay app
// (VRApplication_Overlay) and floats over whatever else runs: a VR game,
// SteamVR's room view, flat app panels. Each layer of the scene (the screen,
// each UI panel) is one overlay. SteamVR's own laser is never used (its
// laser mode takes the controllers and the focus from the game): Manatee
// reads the controllers through IVRInput, acts on a hand only while it
// points at Manatee, and draws its own laser and cursor. A black overlay in
// front of the head (the background dim) can darken everything behind the
// screen. libopenvr_api.so is loaded at run time from SteamVR's own copy,
// so nothing of OpenVR is bundled. See docs/overlay.md.
#include <dlfcn.h>
#include <unistd.h>

#include <openvr.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include "app/script.h"
#include "core/log.h"
#include "core/paths.h"
#include "gfx/scene_renderer.h"
#include "input/gestures.h"
#include "platform/egl_context.h"
#include "platform/frontend.h"
#include "scene/overlay_cards.h"

namespace mt {

namespace {

// The entry points of libopenvr_api.so the front end needs. The inline
// helpers in openvr.h (VR_Init, VROverlay() and the rest) call these
// directly, so they are not used here.
struct OpenVrApi {
  void* lib = nullptr;
  uint32_t (*initInternal2)(vr::EVRInitError*, vr::EVRApplicationType, const char*) = nullptr;
  void (*shutdownInternal)() = nullptr;
  bool (*isInterfaceVersionValid)(const char*) = nullptr;
  void* (*getGenericInterface)(const char*, vr::EVRInitError*) = nullptr;
  const char* (*initErrorText)(vr::EVRInitError) = nullptr;

  // SteamOS links /usr/lib/libopenvr_api.so to SteamVR's own copy.
  bool load() {
    const char* paths[] = {"libopenvr_api.so", "/usr/lib/libopenvr_api.so",
                           "/opt/steamvr/bin/linuxarm64/libopenvr_api.so"};
    for (const char* p : paths) {
      lib = dlopen(p, RTLD_NOW | RTLD_LOCAL);
      if (lib) {
        LOGI("overlay: loaded %s", p);
        break;
      }
    }
    if (!lib) {
      LOGE("overlay: could not load libopenvr_api.so: %s", dlerror());
      return false;
    }
    auto sym = [&](auto& fn, const char* name) {
      fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(lib, name));
      if (!fn) LOGE("overlay: libopenvr_api.so lacks %s", name);
      return fn != nullptr;
    };
    return sym(initInternal2, "VR_InitInternal2") && sym(shutdownInternal, "VR_ShutdownInternal") &&
           sym(isInterfaceVersionValid, "VR_IsInterfaceVersionValid") &&
           sym(getGenericInterface, "VR_GetGenericInterface") &&
           sym(initErrorText, "VR_GetVRInitErrorAsEnglishDescription");
  }
  template <class T>
  T* get(const char* version) {
    vr::EVRInitError e = vr::VRInitError_None;
    void* p = getGenericInterface(version, &e);
    if (!p || e != vr::VRInitError_None) {
      LOGE("overlay: no %s: %s", version, initErrorText(e));
      return nullptr;
    }
    return static_cast<T*>(p);
  }
};

// Poses are in SteamVR's seated universe: its origin is the head at the
// last recenter, like the LOCAL space the OpenXR mode uses.
constexpr vr::ETrackingUniverseOrigin kUniverse = vr::TrackingUniverseSeated;

Pose fromMatrix(const vr::HmdMatrix34_t& mat) {
  const auto& m = mat.m;
  Quat q;
  float tr = m[0][0] + m[1][1] + m[2][2];
  if (tr > 0) {
    float s = std::sqrt(tr + 1) * 2;
    q = {(m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s, 0.25f * s};
  } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
    float s = std::sqrt(1 + m[0][0] - m[1][1] - m[2][2]) * 2;
    q = {0.25f * s, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s, (m[2][1] - m[1][2]) / s};
  } else if (m[1][1] > m[2][2]) {
    float s = std::sqrt(1 + m[1][1] - m[0][0] - m[2][2]) * 2;
    q = {(m[0][1] + m[1][0]) / s, 0.25f * s, (m[1][2] + m[2][1]) / s, (m[0][2] - m[2][0]) / s};
  } else {
    float s = std::sqrt(1 + m[2][2] - m[0][0] - m[1][1]) * 2;
    q = {(m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, 0.25f * s, (m[1][0] - m[0][1]) / s};
  }
  return {{m[0][3], m[1][3], m[2][3]}, q.normalized()};
}

vr::HmdMatrix34_t toMatrix(const Pose& p) {
  Vec3 x = p.orientation.rotate({1, 0, 0}), y = p.orientation.rotate({0, 1, 0}), z = p.orientation.rotate({0, 0, 1});
  vr::HmdMatrix34_t m;
  float cols[4][3] = {{x.x, x.y, x.z}, {y.x, y.y, y.z}, {z.x, z.y, z.z}, {p.position.x, p.position.y, p.position.z}};
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c) m.m[r][c] = cols[c][r];
  return m;
}

// MANATEE_OVERLAY_FLIP=1 shows textures upside down from the default, in
// case SteamVR's GL path wants the other row order.
const bool kFlip = [] {
  const char* v = std::getenv("MANATEE_OVERLAY_FLIP");
  return v && std::strcmp(v, "1") == 0;
}();


// The world point at (u, v) of a layer, both 0..1 from the top left.
Vec3 pointOn(const Layer& l, float u, float v) {
  float y = (0.5f - v) * l.height;
  if (l.shape == Layer::Shape::Cylinder && l.radius > 0) {
    // Cylinder layers are posed at the axis, viewing toward -Z.
    float a = (u - 0.5f) * l.width / l.radius;
    return l.pose.transform({l.radius * std::sin(a), y, -l.radius * std::cos(a)});
  }
  return l.pose.transform({(u - 0.5f) * l.width, y, 0});
}

// One overlay and its texture. SteamVR copies the texture into images of
// its own when it is submitted, so one is enough.
class OverlaySurface : public Surface {
 public:
  OverlaySurface(vr::IVROverlay* ov, vr::VROverlayHandle_t h, int w, int hgt, std::string name,
                 std::vector<OverlaySurface*>* live)
      : ov_(ov), handle_(h), name_(std::move(name)), live_(live) {
    width = w;
    height = hgt;
    rt_.create(w, hgt, GL_SRGB8_ALPHA8);
    live_->push_back(this);
  }
  ~OverlaySurface() override {
    live_->erase(std::find(live_->begin(), live_->end(), this));
    if (handle_ != vr::k_ulOverlayHandleInvalid) ov_->DestroyOverlay(handle_);
    rt_.destroy();
  }
  const RenderTarget& begin() override { return rt_; }
  void end() override { pending_ = true; }
  GLuint sampleTexture() const override { return 0; }
  GLuint shownTexture() const override { return submitted_ ? rt_.texture() : 0; }

  vr::VROverlayHandle_t handle() const { return handle_; }
  // Shown and taking the laser.
  bool takesLaser() const { return visible_ && interactive_; }
  // Whether a ray meets the part of this overlay that takes hits, grown on
  // every side by `grow` times the distance from the ray's origin to where
  // it meets the overlay. Curved overlays are taken as flat through the
  // middle of their surface: close enough for pointing.
  bool rayHits(const Ray& ray, float grow) const {
    if (!takesLaser() || !inScene) return false;
    Pose pose = layer.pose;
    if (layer.shape == Layer::Shape::Cylinder && layer.radius > 0) pose = layer.pose * Pose{{0, 0, -layer.radius}, {}};
    Vec3 n = pose.orientation.rotate({0, 0, 1});
    float den = dot(ray.dir, n);
    if (std::fabs(den) < 1e-5f) return false;
    float t = dot(pose.position - ray.origin, n) / den;
    if (t <= 0) return false;
    float margin = grow * std::max(t, 0.3f);
    Vec3 l = pose.inverseTransform(ray.at(t));
    float x0 = (layer.hitX - 0.5f) * layer.width - margin, x1 = (layer.hitX + layer.hitW - 0.5f) * layer.width + margin;
    float y1 = (0.5f - layer.hitY) * layer.height + margin, y0 = (0.5f - layer.hitY - layer.hitH) * layer.height - margin;
    return l.x >= x0 && l.x <= x1 && l.y >= y0 && l.y <= y1;
  }
  const std::string& name() const { return name_; }

  // Hands a newly drawn image to SteamVR.
  void submit() {
    if (!pending_ || handle_ == vr::k_ulOverlayHandleInvalid) return;
    pending_ = false;
    vr::Texture_t t{reinterpret_cast<void*>(uintptr_t(rt_.texture())), vr::TextureType_OpenGL, vr::ColorSpace_Auto};
    vr::EVROverlayError e = ov_->SetOverlayTexture(handle_, &t);
    if (e != vr::VROverlayError_None) {
      if (errors_++ < 3)
        LOGE("overlay %s: SetOverlayTexture failed: %s", name_.c_str(), ov_->GetOverlayErrorNameFromEnum(e));
      return;
    }
    if (!submitted_)
      LOGI("overlay %s: first texture submitted (%dx%d, GL texture %u)", name_.c_str(), width, height, rt_.texture());
    submitted_ = true;
  }

  // Places the overlay as the layer says, setting only what changed.
  void place(const Layer& l, uint32_t sort, float alpha) {
    layer = l;
    inScene = true;
    Pose pose = l.pose;
    float curvature = 0;
    if (l.shape == Layer::Shape::Cylinder && l.radius > 0) {
      // A curved overlay is placed by the middle of its surface and bends
      // toward +Z, the viewer.
      pose = l.pose * Pose{{0, 0, -l.radius}, {}};
      curvature = std::min(l.width / (2 * kPi * l.radius), 1.f);
    }
    // No overlay takes SteamVR input, so SteamVR does not move them; the
    // transform is set when it changes, and again after a recenter
    // (forceTransform).
    vr::HmdMatrix34_t m = toMatrix(pose);
    if (forceNext_ || !matrixSet_ || std::memcmp(&m, &matrix_, sizeof m) != 0) {
      matrix_ = m;
      matrixSet_ = true;
      forceNext_ = false;
      ov_->SetOverlayTransformAbsolute(handle_, kUniverse, &m);
    }
    setHits(l);
    if (l.width != width_) ov_->SetOverlayWidthInMeters(handle_, width_ = l.width);
    if (curvature != curvature_) ov_->SetOverlayCurvature(handle_, curvature_ = curvature);
    // Texels as wide as the layer's shape needs: width over height in
    // meters against the texture's.
    float aspect = l.height > 0 ? (float(height) * l.width) / (float(width) * l.height) : 1.f;
    if (std::fabs(aspect - aspect_) > 1e-4f) ov_->SetOverlayTexelAspect(handle_, aspect_ = aspect);
    if (sort != sort_) ov_->SetOverlaySortOrder(handle_, sort_ = sort);
    if (alpha != alpha_) ov_->SetOverlayAlpha(handle_, alpha_ = alpha);
    if (l.blend != blend_ || !flagsSet_) {
      blend_ = l.blend;
      flagsSet_ = true;
      ov_->SetOverlayFlag(handle_, vr::VROverlayFlags_IsPremultiplied, l.blend);
      ov_->SetOverlayFlag(handle_, vr::VROverlayFlags_IgnoreTextureAlpha, !l.blend);
    }
    if (!visible_ && submitted_) {
      vr::EVROverlayError e = ov_->ShowOverlay(handle_);
      if (e != vr::VROverlayError_None)
        LOGE("overlay %s: ShowOverlay failed: %s", name_.c_str(), ov_->GetOverlayErrorNameFromEnum(e));
      else if (!everShown_)
        LOGI("overlay %s: shown, sort order %u, %.2f m wide at (%.2f %.2f %.2f), curvature %.3f", name_.c_str(),
             sort, l.width, pose.position.x, pose.position.y, pose.position.z, curvature);
      everShown_ = true;
      visible_ = true;
    }
  }
  // Whether the app takes hits on this overlay (for Manatee's own laser).
  void setHits(const Layer& l) { interactive_ = l.interactive; }

  // Sets the transform again on the next place (after a recenter).
  void forceTransform() { forceNext_ = true; }

  void hide() {
    inScene = false;
    if (!visible_) return;
    ov_->HideOverlay(handle_);
    visible_ = false;
  }

  Layer layer;           // as placed last
  bool inScene = false;  // in the scene this frame
  uint64_t cardKey = 0;  // handle cards: what the texture holds

 private:
  vr::IVROverlay* ov_;
  vr::VROverlayHandle_t handle_;
  std::string name_;
  std::vector<OverlaySurface*>* live_;
  RenderTarget rt_;
  bool pending_ = false, submitted_ = false;
  uint64_t errors_ = 0;
  // What SteamVR has, to skip calls that change nothing.
  vr::HmdMatrix34_t matrix_{};
  bool matrixSet_ = false, interactive_ = true, forceNext_ = false;
  float box_[4] = {0, 0, 1, 1};
  float width_ = -1, curvature_ = -1, aspect_ = -1, alpha_ = -1;
  uint32_t sort_ = UINT32_MAX;
  bool blend_ = false, flagsSet_ = false, visible_ = false, everShown_ = false;
};

// The background dim: a black overlay in front of the head, far off and wide enough
// to fill the view (78 degrees each way), sorted behind everything else.
// It is placed in the world each frame at the head's predicted pose, not
// fixed to the headset: fixed to the headset (and nearer than the
// screen) it was drawn over the screen on the Frame, whatever its sort
// order, so SteamVR seems to draw headset-fixed overlays after the
// others. Placed in the world it is sorted with Manatee's own overlays.
constexpr float kDimDistance = 40.0f, kDimWidth = 400.0f;

class OverlayFrontend : public SurfaceFactory, public ScriptHost {
 public:
  explicit OverlayFrontend(const FrontendOptions& o) : opts_(o) { opts_.app.video.timed = false; }
  int run();

  std::unique_ptr<Surface> createSurface(int w, int h, bool, const char* name) override {
    std::string key = "manatee." + std::to_string(getpid()) + "." + name + "." + std::to_string(++surfaceCount_);
    std::string label = std::string("Manatee ") + name;
    vr::VROverlayHandle_t handle = vr::k_ulOverlayHandleInvalid;
    vr::EVROverlayError e = overlay_->CreateOverlay(key.c_str(), label.c_str(), &handle);
    if (e != vr::VROverlayError_None) {
      LOGE("overlay %s: CreateOverlay failed: %s", name, overlay_->GetOverlayErrorNameFromEnum(e));
      handle = vr::k_ulOverlayHandleInvalid;
    } else {
      // No SteamVR input on any overlay: SteamVR's laser mode would take
      // the controllers and the focus from the game. Manatee reads the
      // controllers and draws its own laser instead.
      overlay_->SetOverlayInputMethod(handle, vr::VROverlayInputMethod_None);
      if (kFlip) {
        vr::VRTextureBounds_t b{0, 1, 1, 0};
        overlay_->SetOverlayTextureBounds(handle, &b);
      }
      LOGI("overlay %s: created (%dx%d)", name, w, h);
    }
    return std::make_unique<OverlaySurface>(overlay_, handle, w, h, name, &live_);
  }
  bool supportsCylinderLayers() const override { return true; }
  bool supportsPassthrough() const override { return false; }
  bool supportsBackgroundDim() const override { return true; }
  // No projection layer, and one picture for both eyes: 3D and 180/360
  // video show the left eye's picture on the flat screen.
  bool supportsImmersive() const override { return false; }

  // Scripts: pointer commands act as a right hand pointing at the screen
  // (0..1 across and down it); keys go in as they are.
  void scriptPoint(float nx, float ny) override {
    simPointer_ = true;
    simAim_ = {nx, ny};
  }
  void scriptButton(bool grab, bool down) override {
    simPointer_ = true;
    (grab ? simGrab_ : simSelect_) = down;
  }
  void scriptKey(NavKey k) override { scriptKeys_.push_back(k); }
  void scriptWheel(float) override {}
  void scriptStick(float, float) override {}
  void scriptHead(float, float) override {}
  void scriptScreenshot(const std::string&) override { LOGW("script: shot is not supported in overlay mode"); }
  void scriptText(const std::string&) override {}
  void scriptPerf(bool) override {}
  void scriptQuit() override { quit_ = true; }
  App& scriptApp() override { return *app_; }

 private:
  bool initVr();
  void initInput();
  void initDim();
  void pollSystemEvents();
  InputFrame readInput(double now, float dt);
  Pose devicePose(vr::TrackedDeviceIndex_t d, bool& valid) const;
  void readHands(InputFrame& in, double now);
  void present();
  void shutdown();
  std::string sceneApp();
  void logSceneApp();

  FrontendOptions opts_;
  std::unique_ptr<App> app_;
  ScriptRunner script_;
  EglContext egl_;
  OpenVrApi api_;
  bool vrUp_ = false;
  vr::IVRSystem* system_ = nullptr;
  vr::IVROverlay* overlay_ = nullptr;
  vr::IVRInput* input_ = nullptr;
  vr::IVRApplications* apps_ = nullptr;
  std::vector<OverlaySurface*> live_;
  int surfaceCount_ = 0;
  // Corner handles and the grab bar: one small overlay each, drawn from
  // the scene's overlay shapes.
  static constexpr int kCardPx = 512;
  SceneRenderer renderer_;
  // By the shapes' group: corner brackets 0..3, turn arcs 10..13, the
  // grab bar 100, laser pieces 200.., cursors 230.. Each handle keeps its overlay while others come and go,
  // so the laser stays on it.
  std::map<int, std::unique_ptr<OverlaySurface>> cards_;
  void presentCards(const SceneFrame& scene, uint32_t& sort, float alpha);
  bool quit_ = false;
  // The headset's sensor says "off" for a moment now and then (a nudge, a
  // look under it). Hidden pauses a film and drops an AirPlay phone, so it
  // waits until the headset has been off this long.
  static constexpr double kOffGraceS = 3.0;
  double offSince_ = -1;  // when the headset went off; -1: on, or already hidden
  bool offPending_ = false;
  void checkHeadsetOff(double now);
  vr::TrackedDevicePose_t poses_[vr::k_unMaxTrackedDeviceCount] = {};

  vr::VROverlayHandle_t dim_ = vr::k_ulOverlayHandleInvalid;
  float dimShown_ = -1;

  // IVRInput at normal priority: the player's buttons, per hand. A hand's
  // input counts only while it points at Manatee or holds a press it
  // started there; otherwise the game has it to itself.
  vr::VRActionSetHandle_t actionSet_ = vr::k_ulInvalidActionSetHandle;
  // Only the trigger and grip, and the stick while a press holds a move
  // of the screen: buttons and sticks otherwise belong to the game.
  vr::VRActionHandle_t select_ = vr::k_ulInvalidActionHandle, grab_ = vr::k_ulInvalidActionHandle;
  vr::VRActionHandle_t aim_ = vr::k_ulInvalidActionHandle, push_ = vr::k_ulInvalidActionHandle;
  vr::VRInputValueHandle_t handSource_[2] = {vr::k_ulInvalidInputValueHandle, vr::k_ulInvalidInputValueHandle};
  struct Hand {
    bool pointing = false;   // the aim ray is on Manatee (with hysteresis)
    double offAt = 0;        // pointing ends after a short hold
    bool engaged = false;    // a press started while pointing is held
    bool selectWas = false;  // select hysteresis, as in the OpenXR mode
    bool gripWas = false, selectPressWas = false;
    bool selectOurs = false, gripOurs = false;  // the press started while pointing
    float shown = 0;         // the laser's fade
    // The aim pose's offset from the raw controller pose, once the aim
    // pose has been seen: held while the aim pose is briefly missing, so
    // the ray never jumps to the raw pose.
    bool haveAimOffset = false;
    Pose aimOffset;
    int aimSource = -1;      // last logged: 0 raw, 1 aim pose, 2 held offset
    double ignoredLog = -10; // ignored presses are logged at most every 5 s
    bool activeLogged = false, active = false;
  } hands_[2];
  // MANATEE_OVERLAY_CLAIM=point: overlay global priority while a hand
  // points at Manatee, so the game does not also see those presses. A
  // test; off by default.
  bool claimPoint_ = [] {
    const char* v = std::getenv("MANATEE_OVERLAY_CLAIM");
    return v && std::strcmp(v, "point") == 0;
  }();
  bool claimed_ = false;
  float predictSeconds_ = 0;
  Pose head_;
  Vec3 eyeL_, eyeR_;  // each eye from the head device's origin, as last logged
  bool eyesLogged_ = false;
  uint64_t pressCount_ = 0;
  std::string sceneApp_;

  std::vector<NavKey> scriptKeys_;
  bool simPointer_ = false, simSelect_ = false, simGrab_ = false;
  Vec2 simAim_{0.5f, 0.5f};
};

bool OverlayFrontend::initVr() {
  if (!api_.load()) return false;
  vr::EVRInitError err = vr::VRInitError_None;
  api_.initInternal2(&err, vr::VRApplication_Overlay, nullptr);
  if (err != vr::VRInitError_None) {
    LOGE("overlay: VR_Init as an overlay app failed: %s", api_.initErrorText(err));
    return false;
  }
  vrUp_ = true;
  for (const char* v : {vr::IVRSystem_Version, vr::IVROverlay_Version, vr::IVRInput_Version, vr::IVRApplications_Version})
    if (!api_.isInterfaceVersionValid(v)) {
      LOGE("overlay: SteamVR does not offer %s", v);
      return false;
    }
  system_ = api_.get<vr::IVRSystem>(vr::IVRSystem_Version);
  overlay_ = api_.get<vr::IVROverlay>(vr::IVROverlay_Version);
  input_ = api_.get<vr::IVRInput>(vr::IVRInput_Version);
  apps_ = api_.get<vr::IVRApplications>(vr::IVRApplications_Version);
  if (!system_ || !overlay_) return false;
  char model[128] = "";
  system_->GetStringTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_ModelNumber_String, model,
                                          sizeof model);
  LOGI("overlay: VR_Init as an overlay app: ok (%s, %s, %s), headset %s", vr::IVRSystem_Version,
       vr::IVROverlay_Version, vr::IVRInput_Version, model);
  return true;
}

void OverlayFrontend::initDim() {
  std::string key = "manatee." + std::to_string(getpid()) + ".dim";
  vr::EVROverlayError e = overlay_->CreateOverlay(key.c_str(), "Manatee background dim", &dim_);
  if (e != vr::VROverlayError_None) {
    LOGE("overlay dim: CreateOverlay failed: %s", overlay_->GetOverlayErrorNameFromEnum(e));
    dim_ = vr::k_ulOverlayHandleInvalid;
    return;
  }
  // Black, from memory: it does not depend on the GL texture path.
  uint8_t black[4 * 4 * 4] = {};
  for (int i = 3; i < int(sizeof black); i += 4) black[i] = 255;
  e = overlay_->SetOverlayRaw(dim_, black, 4, 4, 4);
  if (e != vr::VROverlayError_None)
    LOGE("overlay dim: SetOverlayRaw failed: %s", overlay_->GetOverlayErrorNameFromEnum(e));
  overlay_->SetOverlayWidthInMeters(dim_, kDimWidth);
  e = overlay_->SetOverlaySortOrder(dim_, 0);
  if (e != vr::VROverlayError_None)
    LOGE("overlay dim: SetOverlaySortOrder failed: %s", overlay_->GetOverlayErrorNameFromEnum(e));
  LOGI("overlay dim: ready, sort order 0, in the world %.0f m ahead of the head (off until the quick bar's Background dim "
       "turns it up); Manatee's other overlays sort from 1",
       kDimDistance);
}

void OverlayFrontend::initInput() {
  if (!input_) return;
  char real[PATH_MAX];
  std::string manifest = assetPath("openvr/actions.json");
  if (realpath(manifest.c_str(), real)) manifest = real;
  vr::EVRInputError e = input_->SetActionManifestPath(manifest.c_str());
  if (e != vr::VRInputError_None) {
    LOGE("overlay input: SetActionManifestPath(%s) failed: %d; no controller input", manifest.c_str(), int(e));
    input_ = nullptr;
    return;
  }
  input_->GetActionSetHandle("/actions/player", &actionSet_);
  auto action = [&](const char* name, vr::VRActionHandle_t& h) {
    input_->GetActionHandle((std::string("/actions/player/in/") + name).c_str(), &h);
  };
  action("select", select_);
  action("grab", grab_);
  action("aim", aim_);
  action("push", push_);
  input_->GetInputSourceHandle("/user/hand/left", &handSource_[0]);
  input_->GetInputSourceHandle("/user/hand/right", &handSource_[1]);
  LOGI("overlay input: actions from %s, normal priority%s; a hand counts while it points at Manatee", manifest.c_str(),
       claimPoint_ ? ", overlay global priority while pointing (MANATEE_OVERLAY_CLAIM=point)" : "");
}

std::string OverlayFrontend::sceneApp() {
  if (!apps_) return "unknown";
  uint32_t pid = apps_->GetCurrentSceneProcessId();
  if (!pid) return "none";
  char key[vr::k_unMaxApplicationKeyLength] = "";
  if (apps_->GetApplicationKeyByProcessId(pid, key, sizeof key) != vr::VRApplicationError_None || !key[0])
    return "pid " + std::to_string(pid);
  return key;
}

void OverlayFrontend::logSceneApp() {
  std::string now = sceneApp();
  if (now == sceneApp_) return;
  sceneApp_ = now;
  LOGI("overlay: scene app now %s", now.c_str());
}

void OverlayFrontend::pollSystemEvents() {
  vr::VREvent_t e;
  while (system_->PollNextEvent(&e, sizeof e)) {
    switch (e.eventType) {
      case vr::VREvent_Quit:
        LOGI("overlay: SteamVR is quitting; exiting");
        system_->AcknowledgeQuit_Exiting();
        quit_ = true;
        break;
      case vr::VREvent_SceneApplicationChanged: logSceneApp(); break;
      case vr::VREvent_SeatedZeroPoseReset:
        // The seated origin moved (a recenter): follow it, as the OpenXR
        // mode follows a change of LOCAL space, and set every overlay's
        // transform again.
        LOGI("overlay: SteamVR recentered");
        if (app_) app_->recenter(true);
        for (OverlaySurface* s : live_) s->forceTransform();
        break;
      case vr::VREvent_TrackedDeviceUserInteractionStarted:
        if (e.trackedDeviceIndex == vr::k_unTrackedDeviceIndex_Hmd && app_) {
          if (offPending_) {
            LOGI("overlay: headset on again within %.0f s; carrying on", kOffGraceS);
          } else {
            LOGI("overlay: headset on");
            app_->setLifecycle(Lifecycle::Focused);
          }
          offPending_ = false;
        }
        break;
      case vr::VREvent_TrackedDeviceUserInteractionEnded:
        if (e.trackedDeviceIndex == vr::k_unTrackedDeviceIndex_Hmd && app_ && !offPending_) {
          LOGI("overlay: headset off");
          offPending_ = true;
          offSince_ = -1;  // stamped by checkHeadsetOff with the loop's clock
        }
        break;
      default: break;
    }
  }
}

void OverlayFrontend::checkHeadsetOff(double now) {
  if (!offPending_) return;
  if (offSince_ < 0) offSince_ = now;
  if (now - offSince_ < kOffGraceS) return;
  offPending_ = false;
  LOGI("overlay: headset off for %.0f s", kOffGraceS);
  app_->setLifecycle(Lifecycle::Hidden);
}

Pose OverlayFrontend::devicePose(vr::TrackedDeviceIndex_t d, bool& valid) const {
  valid = d < vr::k_unMaxTrackedDeviceCount && poses_[d].bPoseIsValid;
  return valid ? fromMatrix(poses_[d].mDeviceToAbsoluteTracking) : Pose{};
}

// Each hand as a controller pointer, as in the OpenXR mode: its aim ray
// (the app filters it and draws the laser and the cursor from it, so beam,
// dot and drag share one ray), and its buttons, which count only while the
// hand points at Manatee or holds a press it started there.
void OverlayFrontend::readHands(InputFrame& in, double now) {
  bool anyPointing = hands_[0].pointing || hands_[1].pointing || hands_[0].engaged || hands_[1].engaged;
  bool claim = claimPoint_ && anyPointing;
  if (claim != claimed_) {
    claimed_ = claim;
    LOGI("overlay input: %s", claim ? "claiming the buttons (a hand points at Manatee)" : "buttons go back to the game");
  }
  bool actions = false;
  if (input_ && actionSet_ != vr::k_ulInvalidActionSetHandle) {
    vr::VRActiveActionSet_t set{};
    set.ulActionSet = actionSet_;
    set.ulRestrictedToDevice = vr::k_ulInvalidInputValueHandle;
    set.nPriority = claim ? vr::k_nActionSetOverlayGlobalPriorityMin : 0;
    actions = input_->UpdateActionState(&set, sizeof set, 1) == vr::VRInputError_None;
  }
  for (int h = 0; h < 2; ++h) {
    Hand& hd = hands_[h];
    vr::VRInputValueHandle_t src = handSource_[h];
    auto digital = [&](vr::VRActionHandle_t a, bool* active = nullptr) {
      vr::InputDigitalActionData_t d{};
      bool ok = actions && input_->GetDigitalActionData(a, &d, sizeof d, src) == vr::VRInputError_None;
      if (active) *active = ok && d.bActive;
      return ok && d.bActive && d.bState;
    };
    // The aim pose. Once it has been seen, a moment without it keeps its
    // last offset from the raw controller pose, so the ray stays where the
    // aim pose would be; only before it has ever been seen is the raw pose
    // used as it is.
    vr::TrackedDeviceIndex_t dev = system_->GetTrackedDeviceIndexForControllerRole(
        h ? vr::TrackedControllerRole_RightHand : vr::TrackedControllerRole_LeftHand);
    bool rawValid = false;
    Pose raw = devicePose(dev, rawValid);
    Pose aim;
    bool valid = false;
    int source = 0;
    if (actions && aim_ != vr::k_ulInvalidActionHandle) {
      vr::InputPoseActionData_t d{};
      if (input_->GetPoseActionDataForNextFrame(aim_, kUniverse, &d, sizeof d, src) == vr::VRInputError_None &&
          d.bActive && d.pose.bPoseIsValid) {
        aim = fromMatrix(d.pose.mDeviceToAbsoluteTracking);
        valid = true;
        source = 1;
        if (rawValid) {
          hd.aimOffset = raw.inverse() * aim;
          hd.haveAimOffset = true;
        }
      }
    }
    if (!valid && rawValid) {
      aim = hd.haveAimOffset ? raw * hd.aimOffset : raw;
      valid = true;
      source = hd.haveAimOffset ? 2 : 0;
    }
    // Log a change of source, not a brief gap the held offset covers.
    int logged = source == 2 ? 1 : source;
    if (valid && logged != hd.aimSource) {
      hd.aimSource = logged;
      LOGI("overlay input: %s hand aims from the %s", h ? "right" : "left",
           logged ? "aim pose (IVRInput)" : "raw controller pose (no aim pose yet)");
    }
    Ray ray{aim.position, aim.forward()};
    if (simPointer_ && h == 1) {
      // A script's right hand: aimed at a point on the screen.
      for (const OverlaySurface* s : live_)
        if (s->layer.screen && s->inScene) {
          Vec3 target = pointOn(s->layer, simAim_.x, simAim_.y);
          Vec3 origin = s->layer.pose.transform({0.18f, -0.32f, 2.2f});
          ray = {origin, normalize(target - origin)};
          valid = true;
        }
    }

    // Pointing, with hysteresis: on inside the hit area grown by 3% of the
    // distance, off only outside one grown by 8%, after a short hold. The
    // app's own hit with its filtered ray (last frame) counts too, so
    // where the cursor shows on Manatee the trigger always counts.
    bool hit = valid && app_->pointerOnManatee(h);
    if (valid)
      for (const OverlaySurface* s : live_)
        if (s->rayHits(ray, hd.pointing ? 0.08f : 0.03f)) hit = true;
    if (hit) hd.offAt = now + 0.3;
    bool pointing = valid && (hit || now < hd.offAt);
    if (pointing != hd.pointing) {
      hd.pointing = pointing;
      LOGI("overlay input: %s hand %s", h ? "right" : "left", pointing ? "points at Manatee" : "points away");
    }

    // Select: the trigger, with hysteresis on its pull (or a click).
    vr::InputAnalogActionData_t sd{};
    float pull = actions && input_->GetAnalogActionData(select_, &sd, sizeof sd, src) == vr::VRInputError_None &&
                         sd.bActive
                     ? sd.x
                     : 0.f;
    bool selDown = hd.selectWas ? pull > 0.35f : pull > 0.7f;
    hd.selectWas = selDown;
    bool active = false;
    bool gripDown = digital(grab_, &active);
    // A real press on the right hand ends a script's simulated one.
    if (h == 1 && simPointer_ && ((selDown && !hd.selectPressWas) || (gripDown && !hd.gripWas))) simPointer_ = false;
    if (simPointer_ && h == 1) {
      selDown = simSelect_;
      gripDown = simGrab_;
    }
    if (active != hd.active || !hd.activeLogged) {
      hd.activeLogged = true;
      hd.active = active;
      LOGI("overlay input: %s hand's grip is %s (scene app %s%s)", h ? "right" : "left",
           active ? "active" : "not active", sceneApp_.c_str(), claimed_ ? ", claimed" : "");
    }

    // Only a press that starts while the hand points at Manatee counts, and
    // it keeps the hand engaged until its release; a button already held
    // (in a game) when the hand sweeps across Manatee does nothing.
    bool selEdge = selDown && !hd.selectPressWas, gripEdge = gripDown && !hd.gripWas;
    hd.selectPressWas = selDown;
    hd.gripWas = gripDown;
    if (selEdge) hd.selectOurs = pointing;
    if (gripEdge) hd.gripOurs = pointing;
    if (!selDown) hd.selectOurs = false;
    if (!gripDown) hd.gripOurs = false;
    hd.engaged = hd.selectOurs || hd.gripOurs;
    bool counts = pointing || hd.engaged;
    bool anyPressed = selEdge || gripEdge;
    if (anyPressed && pointing) {
      ++pressCount_;
      LOGI("overlay input: %s hand press acted on (scene app %s)", h ? "right" : "left", sceneApp_.c_str());
    } else if (anyPressed && now - hd.ignoredLog > 5) {
      hd.ignoredLog = now;
      LOGI("overlay input: %s hand press ignored (not pointing at Manatee)", h ? "right" : "left");
    }

    // The laser fades in while the hand counts and out after.
    float target = counts ? 1.f : 0.f;
    hd.shown += (target - hd.shown) * (1.0f - std::exp(-std::max(in.dt, 0.f) / 0.06f));
    if (std::fabs(hd.shown - target) < 0.01f) hd.shown = target;

    PointerState p;
    p.id = h;
    p.source = PointerSource::Controller;
    p.active = valid && hd.shown > 0.01f;
    p.ray = ray;
    p.right = aim.right();
    p.shown = hd.shown;
    p.select = hd.selectOurs;
    p.grab = hd.gripOurs;
    if (p.select || p.grab) in.userActive = true;
    // The stick's up and down push and pull the screen, only while this
    // hand holds a press it started on Manatee: the app uses it only while
    // that press moves the screen. No sideways (resize) and no navigation.
    if (hd.engaged) {
      vr::InputAnalogActionData_t d{};
      if (actions && input_->GetAnalogActionData(push_, &d, sizeof d, src) == vr::VRInputError_None && d.bActive)
        p.stick = {0, std::fabs(d.y) > 0.15f ? d.y : 0.f};
    }
    in.pointers.push_back(p);
  }
}

InputFrame OverlayFrontend::readInput(double now, float dt) {
  InputFrame in;
  in.time = now;
  in.dt = dt;
  // Poses for when this frame reaches the display.
  system_->GetDeviceToAbsoluteTrackingPose(kUniverse, predictSeconds_, poses_, vr::k_unMaxTrackedDeviceCount);
  const vr::TrackedDevicePose_t& hp = poses_[vr::k_unTrackedDeviceIndex_Hmd];
  // The HMD's device origin need not sit between the eyes: the app gets
  // the point midway between them, so the screen faces the eyes.
  Vec3 l = fromMatrix(system_->GetEyeToHeadTransform(vr::Eye_Left)).position;
  Vec3 r = fromMatrix(system_->GetEyeToHeadTransform(vr::Eye_Right)).position;
  if (!eyesLogged_ || length(l - eyeL_) > 0.001f || length(r - eyeR_) > 0.001f) {
    Vec3 m = (l + r) * 0.5f;
    LOGI("overlay: eyes at L(%.4f %.4f %.4f) R(%.4f %.4f %.4f) from the head pose; midpoint offset (%.4f %.4f %.4f)",
         l.x, l.y, l.z, r.x, r.y, r.z, m.x, m.y, m.z);
    eyeL_ = l;
    eyeR_ = r;
    eyesLogged_ = true;
  }
  in.head = eyeCenter(fromMatrix(hp.mDeviceToAbsoluteTracking), l, r);
  head_ = in.head;
  in.headOrientationValid = in.headPositionValid = hp.bPoseIsValid;
  in.headOrientationTracked = in.headPositionTracked = hp.bPoseIsValid && hp.eTrackingResult == vr::TrackingResult_Running_OK;
  readHands(in, now);
  for (NavKey k : scriptKeys_) in.keys.push_back(k);
  scriptKeys_.clear();
  return in;
}

void OverlayFrontend::present() {
  const SceneFrame& scene = app_->scene();
  float alpha = std::clamp(scene.shown, 0.f, 1.f);
  for (OverlaySurface* s : live_) s->inScene = false;
  uint32_t sort = 1;
  // New images first, so an overlay never shows before it has one.
  std::vector<std::pair<OverlaySurface*, const Layer*>> layers;
  for (const Layer& l : scene.layers) {
    auto* s = dynamic_cast<OverlaySurface*>(l.surface);
    if (s && s->handle() != vr::k_ulOverlayHandleInvalid) layers.push_back({s, &l});
  }
  glFlush();
  for (auto& [s, l] : layers) s->submit();
  for (auto& [s, l] : layers) s->place(*l, sort++, alpha);
  presentCards(scene, sort, alpha);
  for (OverlaySurface* s : live_)
    if (!s->inScene) s->hide();

  if (dim_ != vr::k_ulOverlayHandleInvalid) {
    float level = std::clamp(scene.backgroundDim * alpha, 0.f, 1.f);
    if (level > 0.001f) {
      vr::HmdMatrix34_t m = toMatrix(head_ * Pose{{0, 0, -kDimDistance}, {}});
      overlay_->SetOverlayTransformAbsolute(dim_, kUniverse, &m);
    }
    if (level != dimShown_) {
      if (level > 0.001f) {
        overlay_->SetOverlayAlpha(dim_, level);
        if (dimShown_ <= 0.001f) overlay_->ShowOverlay(dim_);
      } else {
        overlay_->HideOverlay(dim_);
      }
      LOGI("overlay dim: %d%%", int(std::lround(level * 100)));
      dimShown_ = level;
    }
  }
}

// Corner handles, the grab bar, Manatee's laser and its cursor as small
// overlays on top of the layers. A card's texture is drawn again only when
// what it shows changed.
void OverlayFrontend::presentCards(const SceneFrame& scene, uint32_t& sort, float alpha) {
  Vec3 eye = head_.position;
  std::vector<OverlayCard> cards;
  for (OverlayCard& c : overlayCards(scene.overlay, eye)) {
    if (c.shapes.empty() || c.shapes[0]->group < 0) continue;
    // Handles take Manatee's own laser: their card reaches a bit past the
    // thin shape. Rays and cursors keep theirs tight.
    OverlayShape::Kind k = c.shapes[0]->kind;
    if (k != OverlayShape::Kind::Ray && k != OverlayShape::Kind::Disc) {
      float pad = std::max(length(c.pose.position - eye), 0.4f) * 0.012f;
      c.half.x += pad;
      c.half.y += pad;
    }
    cards.push_back(std::move(c));
  }
  uint32_t base = sort;
  sort += 21;
  for (const OverlayCard& c : cards) {
    int group = c.shapes[0]->group;
    auto& slot = cards_[group];
    if (!slot) {
      std::unique_ptr<Surface> s = createSurface(kCardPx, kCardPx, false, "handle");
      slot.reset(static_cast<OverlaySurface*>(s.release()));
    }
    OverlaySurface& o = *slot;
    if (o.handle() == vr::k_ulOverlayHandleInvalid) continue;
    // What the card holds, in its own frame: a moved screen with the same
    // handles needs no new picture.
    uint64_t key = 1469598103934665603ull;
    auto mixIn = [&](float f) {
      int32_t q = int32_t(std::lround(f * 4096.f));
      key = (key ^ uint32_t(q)) * 1099511628211ull;
    };
    mixIn(c.half.x / std::max(c.half.y, 1e-6f));
    for (const OverlayShape* sh : c.shapes) {
      Vec3 lp = c.pose.inverseTransform(sh->pose.position) * (1.f / c.half.y);
      for (float f : {float(sh->kind), lp.x, lp.y, sh->size.x / c.half.y, sh->size.y / c.half.y, sh->radius / c.half.y,
                      sh->width / c.half.y, sh->aperture, sh->color.r, sh->color.g, sh->color.b, sh->color.a})
        mixIn(f);
    }
    if (key != o.cardKey) {
      o.cardKey = key;
      const RenderTarget& t = o.begin();
      t.bind();
      glViewport(0, 0, kCardPx, kCardPx);
      glClearColor(0, 0, 0, 0);
      glClear(GL_COLOR_BUFFER_BIT);
      gl::enableSrgbWrite(true);
      std::vector<OverlayShape> shapes;
      for (const OverlayShape* sh : c.shapes) shapes.push_back(*sh);
      Mat4 vp = Mat4::ortho(-c.half.x, c.half.x, -c.half.y, c.half.y) * Mat4::view(c.pose);
      renderer_.drawOverlay(shapes, vp, eye);
      gl::enableSrgbWrite(false);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      o.end();
      glFlush();
      o.submit();
    }
    Layer l;
    l.surface = &o;
    l.pose = c.pose;
    l.width = c.half.x * 2;
    l.height = c.half.y * 2;
    l.blend = true;
    // Rays and cursors do not take the laser (a ray would always find its
    // own beam).
    OverlayShape::Kind kind = c.shapes[0]->kind;
    l.interactive = kind != OverlayShape::Kind::Ray && kind != OverlayShape::Kind::Disc;
    // A fixed sort order for each, after the layers: corner brackets, turn
    // arcs, the grab bar, then the lasers and their cursors on top.
    uint32_t order = group < 10    ? uint32_t(group)
                     : group < 100 ? 4 + uint32_t(group - 10)
                     : group < 200 ? 8
                     : group < 230 ? 9 + uint32_t(group - 200)
                                   : 19 + uint32_t(group - 230);
    o.place(l, base + std::min(order, 20u), alpha);
  }
}

void OverlayFrontend::shutdown() {
  cards_.clear();
  if (app_) {
    app_->shutdown();
    app_.reset();
  }
  if (overlay_ && dim_ != vr::k_ulOverlayHandleInvalid) overlay_->DestroyOverlay(dim_);
  dim_ = vr::k_ulOverlayHandleInvalid;
  if (vrUp_) {
    api_.shutdownInternal();
    vrUp_ = false;
    LOGI("overlay: VR_Shutdown");
  }
  egl_.destroy();
}

int OverlayFrontend::run() {
  if (!opts_.script.empty()) script_.parse(opts_.script);
  if (!initVr()) {
    shutdown();
    return 1;
  }
  if (!egl_.create(opts_.gles) || !gl::load(EglContext::getProc) || !renderer_.init()) {
    shutdown();
    return 1;
  }
  initDim();
  initInput();
  logSceneApp();

  app_ = std::make_unique<App>();
  if (!app_->init(opts_.app, this, EglContext::getProc, [] {})) {
    shutdown();
    return 1;
  }
  float hz = system_->GetFloatTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_DisplayFrequency_Float);
  if (hz > 1) {
    LOGI("overlay: display %.1f Hz", hz);
    app_->setDisplayRate(hz);
  }
  {
    // WaitFrameSync returns at the top of a compositor frame: poses are
    // predicted one frame plus the time from vsync to photons ahead.
    float toPhotons = system_->GetFloatTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd,
                                                             vr::Prop_SecondsFromVsyncToPhotons_Float);
    predictSeconds_ = (hz > 1 ? 1.f / hz : 0.011f) + std::max(toPhotons, 0.f);
  }

  using Clock = std::chrono::steady_clock;
  auto start = Clock::now();
  double last = 0;
  bool syncWorks = true;
  uint64_t frames = 0;
  while (!quit_ && !app_->quitRequested() && !quitSignalled()) {
    // Paced by the compositor: WaitFrameSync returns at the top of each of
    // its frames.
    if (syncWorks) {
      vr::EVROverlayError e = overlay_->WaitFrameSync(100);
      if (e != vr::VROverlayError_None && e != vr::VROverlayError_TimedOut) {
        LOGW("overlay: WaitFrameSync failed (%s); pacing by the clock", overlay_->GetOverlayErrorNameFromEnum(e));
        syncWorks = false;
      }
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(hz > 1 ? int(1000 / hz) : 11));
    }
    pollSystemEvents();
    if (quit_) break;
    double now = std::chrono::duration<double>(Clock::now() - start).count();
    float dt = last > 0 ? float(now - last) : 0.f;
    last = now;
    checkHeadsetOff(now);
    script_.step(now, *this);
    // A script's simulated right hand ends with the script.
    if (simPointer_ && !script_.active()) simPointer_ = false;
    InputFrame in = readInput(now, dt);
    app_->update(in);
    app_->renderSurfaces();
    present();
    app_->presented();
    if (frames++ == 0) LOGI("overlay: first frame, %zu layers", app_->scene().layers.size());
  }
  if (pressCount_ == 0 && input_) LOGI("overlay input: no controller button reached the overlay app this run");
  shutdown();
  return 0;
}

}  // namespace

int runOverlay(const FrontendOptions& opts) {
  OverlayFrontend fe(opts);
  return fe.run();
}

}  // namespace mt
