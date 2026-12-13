// SteamVR overlay front end. Manatee runs as an OpenVR overlay app
// (VRApplication_Overlay) and floats over whatever else runs: a VR game,
// SteamVR's room view, flat app panels. Each layer of the scene (the screen,
// each UI panel) is one overlay. Clicks of the SteamVR laser come back as
// overlay mouse events and become the app's pointer; the player's buttons
// come through IVRInput where SteamVR lets them reach an overlay app. A
// black overlay fixed to the head (the void) can darken everything behind
// the screen. libopenvr_api.so is loaded at run time from SteamVR's own
// copy, so nothing of OpenVR is bundled. See docs/overlay.md.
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

// Intersection mask rectangles: the header does not say which edge they
// are measured from. Taken from the top, like texture pixels;
// MANATEE_OVERLAY_MASK=bottom measures from the bottom edge like the
// mouse, =off leaves the masks out. (ComputeOverlayIntersection ignores
// masks, so this could not be found out from SSH.)
const char* const kMask = [] {
  const char* v = std::getenv("MANATEE_OVERLAY_MASK");
  return v && *v ? v : "top";
}();
const bool kMaskFromBottom = std::strcmp(kMask, "bottom") == 0;
const bool kMaskOff = std::strcmp(kMask, "off") == 0;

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
  // `adopt`: when SteamVR moved this overlay, keep its move (movedTo
  // says where) instead of putting it back.
  void place(const Layer& l, uint32_t sort, float alpha, bool adopt = false) {
    moved = false;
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
    vr::HmdMatrix34_t m = toMatrix(pose);
    // SteamVR moves an overlay itself while the thumbstick is held on the
    // laser. The screen takes that move as its new place (the app then
    // moves the panels and handles with it); any other overlay is put
    // back. SteamVR reports the transform in another universe, so the
    // check compares what it reports now with what it reported after the
    // last set.
    bool force = false;
    vr::ETrackingUniverseOrigin origin;
    vr::HmdMatrix34_t now;
    if (matrixSet_ && ov_->GetOverlayTransformAbsolute(handle_, &origin, &now) == vr::VROverlayError_None) {
      if (!readBack_) {
        reported_ = now;
        readBack_ = true;
      } else {
        float diff = 0;
        for (int r = 0; r < 3; ++r)
          for (int c = 0; c < 4; ++c) diff = std::max(diff, std::fabs(now.m[r][c] - reported_.m[r][c]));
        if (diff > 1e-3f) {
          if (adopt) {
            moved = true;
            forceNext_ = true;
            movedOrigin = origin;
            movedTo = now;
            reported_ = now;
            if (movedLogs_++ < 5) LOGI("overlay %s: moved by SteamVR (by %.3f), taken as the screen's place", name_.c_str(), diff);
          } else {
            force = true;
            if (movedLogs_++ < 5) LOGI("overlay %s: moved by SteamVR (by %.3f), put back", name_.c_str(), diff);
          }
        }
      }
    }
    // Moved by SteamVR: left where it is this frame; the app's new place
    // comes with the next.
    // The frame after a move the app's place always goes back to SteamVR,
    // even if it rounds to the old one, so the two never disagree.
    if (!moved && forceNext_) {
      force = true;
      forceNext_ = false;
    }
    if (!moved && (force || !matrixSet_ || std::memcmp(&m, &matrix_, sizeof m) != 0)) {
      matrix_ = m;
      matrixSet_ = true;
      readBack_ = false;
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
  // The laser takes this overlay only where the app takes hits: a panel's
  // box, nothing on a panel that takes none. Elsewhere it passes through
  // to what is behind.
  void setHits(const Layer& l) {
    if (l.interactive != interactive_) {
      interactive_ = l.interactive;
      ov_->SetOverlayInputMethod(handle_, l.interactive ? vr::VROverlayInputMethod_Mouse : vr::VROverlayInputMethod_None);
    }
    float box[4] = {l.hitX, l.hitY, l.hitW, l.hitH};
    if (!l.interactive || kMaskOff || std::memcmp(box, box_, sizeof box) == 0) return;
    std::memcpy(box_, box, sizeof box);
    vr::VROverlayIntersectionMaskPrimitive_t r{};
    r.m_nPrimitiveType = vr::OverlayIntersectionPrimitiveType_Rectangle;
    // In mouse units (texture pixels). kMaskFromBottom: measured like the
    // mouse, from the bottom edge.
    float y = kMaskFromBottom ? (1 - l.hitY - l.hitH) : l.hitY;
    r.m_Primitive.m_Rectangle = {l.hitX * width, y * height, l.hitW * width, l.hitH * height};
    bool whole = l.hitX <= 0 && l.hitY <= 0 && l.hitW >= 1 && l.hitH >= 1;
    vr::EVROverlayError e = ov_->SetOverlayIntersectionMask(handle_, whole ? nullptr : &r, whole ? 0 : 1);
    if (e != vr::VROverlayError_None && maskLogs_++ < 3)
      LOGE("overlay %s: SetOverlayIntersectionMask failed: %s", name_.c_str(), ov_->GetOverlayErrorNameFromEnum(e));
  }

  void hide() {
    inScene = false;
    if (!visible_) return;
    ov_->HideOverlay(handle_);
    visible_ = false;
  }

  Layer layer;           // as placed last
  bool inScene = false;  // in the scene this frame
  // SteamVR moved it (place with `adopt`): where to, as SteamVR reports it.
  bool moved = false;
  vr::ETrackingUniverseOrigin movedOrigin = kUniverse;
  vr::HmdMatrix34_t movedTo{};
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
  vr::HmdMatrix34_t reported_{};
  bool matrixSet_ = false, readBack_ = false, interactive_ = true, forceNext_ = false;
  float box_[4] = {0, 0, 1, 1};
  int movedLogs_ = 0, maskLogs_ = 0;
  float width_ = -1, curvature_ = -1, aspect_ = -1, alpha_ = -1;
  uint32_t sort_ = UINT32_MAX;
  bool blend_ = false, flagsSet_ = false, visible_ = false, everShown_ = false;
};

// The void: a black overlay in front of the head, far off and wide enough
// to fill the view (78 degrees each way), sorted behind everything else.
// It is placed in the world each frame at the head's predicted pose, not
// fixed to the headset: fixed to the headset (and nearer than the
// screen) it was drawn over the screen on the Frame, whatever its sort
// order, so SteamVR seems to draw headset-fixed overlays after the
// others. Placed in the world it is sorted with Manatee's own overlays.
constexpr float kVoidDistance = 40.0f, kVoidWidth = 400.0f;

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
      overlay_->SetOverlayInputMethod(handle, vr::VROverlayInputMethod_Mouse);
      vr::HmdVector2_t scale{{float(w), float(h)}};
      overlay_->SetOverlayMouseScale(handle, &scale);
      // The laser works on the overlay whenever it shows, not only with
      // the dashboard open.
      overlay_->SetOverlayFlag(handle, vr::VROverlayFlags_MakeOverlaysInteractiveIfVisible, true);
      overlay_->SetOverlayFlag(handle, vr::VROverlayFlags_SendVRSmoothScrollEvents, true);
      overlay_->SetOverlayFlag(handle, vr::VROverlayFlags_EnableClickStabilization, true);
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
  bool supportsVoid() const override { return true; }

  // Scripts: pointer commands act as the laser on the screen (0..1 across
  // and down it); keys go in as they are.
  void scriptPoint(float nx, float ny) override {
    simPointer_ = true;
    simAim_ = {nx, ny};
  }
  void scriptButton(bool grab, bool down) override {
    simPointer_ = true;
    (grab ? simGrab_ : simSelect_) = down;
  }
  void scriptKey(NavKey k) override { scriptKeys_.push_back(k); }
  void scriptWheel(float n) override { wheel_ += n; }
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
  void initVoid();
  void pollSystemEvents();
  void pollOverlayEvents();
  InputFrame readInput(double now, float dt);
  Pose devicePose(vr::TrackedDeviceIndex_t d, bool& valid) const;
  void dropMouse();
  void readActions(InputFrame& in, double now);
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
  // grab bar 100. Each handle keeps its overlay while others come and go,
  // so the laser stays on it.
  std::map<int, std::unique_ptr<OverlaySurface>> cards_;
  void presentCards(const SceneFrame& scene, uint32_t& sort, float alpha);
  void adoptScreenMove(OverlaySurface& s);
  bool quit_ = false;
  vr::TrackedDevicePose_t poses_[vr::k_unMaxTrackedDeviceCount] = {};

  vr::VROverlayHandle_t void_ = vr::k_ulOverlayHandleInvalid;
  float voidShown_ = -1;

  // The laser on an overlay, from its mouse events.
  struct Mouse {
    vr::VROverlayHandle_t over = vr::k_ulOverlayHandleInvalid;
    float u = 0.5f, v = 0.5f;  // 0..1 from the top left
    uint32_t buttons = 0;      // EVRMouseButton bits
    vr::TrackedDeviceIndex_t device = vr::k_unTrackedDeviceIndexInvalid;
    bool inside = false;
  } mouse_;
  float wheel_ = 0;
  bool moved_ = false;

  // IVRInput: the player's buttons, if SteamVR passes them to an overlay.
  vr::VRActionSetHandle_t actionSet_ = vr::k_ulInvalidActionSetHandle;
  struct Button {
    const char* name;
    vr::VRActionHandle_t handle = vr::k_ulInvalidActionHandle;
    bool active = false, down = false, logged = false;
  };
  Button accept_{"accept"}, back_{"back"}, menu_{"menu"}, stickClick_{"stick_click"};
  vr::VRActionHandle_t navigate_ = vr::k_ulInvalidActionHandle, grab_ = vr::k_ulInvalidActionHandle;
  vr::VRInputValueHandle_t handSource_[2] = {vr::k_ulInvalidInputValueHandle, vr::k_ulInvalidInputValueHandle};
  bool gripDown_[2] = {false, false};
  Vec2 stick_;
  bool navActive_ = false, navLogged_ = false;
  bool claimAlways_ = false, claimHover_ = false, claimed_ = false;
  float predictSeconds_ = 0;
  Pose head_;
  // A press (laser trigger or grip) keeps its ray on the controller.
  struct Hold {
    bool on = false;
    vr::TrackedDeviceIndex_t device = vr::k_unTrackedDeviceIndexInvalid;
    Vec3 localDir{0, 0, -1};
    Ray ray;
  } hold_;
  TapHold stickTap_{0.6};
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

void OverlayFrontend::initVoid() {
  std::string key = "manatee." + std::to_string(getpid()) + ".void";
  vr::EVROverlayError e = overlay_->CreateOverlay(key.c_str(), "Manatee void", &void_);
  if (e != vr::VROverlayError_None) {
    LOGE("overlay void: CreateOverlay failed: %s", overlay_->GetOverlayErrorNameFromEnum(e));
    void_ = vr::k_ulOverlayHandleInvalid;
    return;
  }
  // Black, from memory: it does not depend on the GL texture path.
  uint8_t black[4 * 4 * 4] = {};
  for (int i = 3; i < int(sizeof black); i += 4) black[i] = 255;
  e = overlay_->SetOverlayRaw(void_, black, 4, 4, 4);
  if (e != vr::VROverlayError_None)
    LOGE("overlay void: SetOverlayRaw failed: %s", overlay_->GetOverlayErrorNameFromEnum(e));
  overlay_->SetOverlayWidthInMeters(void_, kVoidWidth);
  e = overlay_->SetOverlaySortOrder(void_, 0);
  if (e != vr::VROverlayError_None)
    LOGE("overlay void: SetOverlaySortOrder failed: %s", overlay_->GetOverlayErrorNameFromEnum(e));
  LOGI("overlay void: ready, sort order 0, in the world %.0f m ahead of the head (off until the quick bar's Void "
       "turns it up); Manatee's other overlays sort from 1",
       kVoidDistance);
}

void OverlayFrontend::initInput() {
  // Claiming the buttons at overlay global priority is off: on the Frame
  // no action became active even then, and claiming while the laser was on
  // Manatee made the laser drop and come back many times a second. For
  // tests only: MANATEE_OVERLAY_CLAIM=hover claims while the laser is on
  // Manatee, =always all the time.
  if (const char* v = std::getenv("MANATEE_OVERLAY_CLAIM")) {
    claimHover_ = std::strcmp(v, "hover") == 0;
    claimAlways_ = std::strcmp(v, "always") == 0;
  }
  if (!input_) return;
  char real[PATH_MAX];
  std::string manifest = assetPath("openvr/actions.json");
  if (realpath(manifest.c_str(), real)) manifest = real;
  vr::EVRInputError e = input_->SetActionManifestPath(manifest.c_str());
  if (e != vr::VRInputError_None) {
    LOGE("overlay input: SetActionManifestPath(%s) failed: %d; no controller buttons", manifest.c_str(), int(e));
    input_ = nullptr;
    return;
  }
  input_->GetActionSetHandle("/actions/player", &actionSet_);
  for (Button* b : {&accept_, &back_, &menu_, &stickClick_})
    input_->GetActionHandle((std::string("/actions/player/in/") + b->name).c_str(), &b->handle);
  input_->GetActionHandle("/actions/player/in/navigate", &navigate_);
  input_->GetActionHandle("/actions/player/in/grab", &grab_);
  input_->GetInputSourceHandle("/user/hand/left", &handSource_[0]);
  input_->GetInputSourceHandle("/user/hand/right", &handSource_[1]);
  LOGI("overlay input: actions from %s; claim: %s. Press A, B, Y, grip, a d-pad direction or a "
       "stick click; each press shows here as an \"overlay input:\" line",
       manifest.c_str(), claimAlways_ ? "always (MANATEE_OVERLAY_CLAIM=always)"
                         : claimHover_ ? "while the laser is on Manatee (MANATEE_OVERLAY_CLAIM=hover)"
                                       : "never (laser only)");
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
      case vr::VREvent_TrackedDeviceUserInteractionStarted:
        if (e.trackedDeviceIndex == vr::k_unTrackedDeviceIndex_Hmd && app_) {
          LOGI("overlay: headset on");
          app_->setLifecycle(Lifecycle::Focused);
        }
        break;
      case vr::VREvent_TrackedDeviceUserInteractionEnded:
        if (e.trackedDeviceIndex == vr::k_unTrackedDeviceIndex_Hmd && app_) {
          LOGI("overlay: headset off");
          app_->setLifecycle(Lifecycle::Hidden);
        }
        break;
      default: break;
    }
  }
}

void OverlayFrontend::pollOverlayEvents() {
  // Events from all overlays in the order they happened: the laser can
  // move from one overlay to the next within a frame.
  struct Ev {
    vr::VREvent_t e;
    const OverlaySurface* s;
  };
  std::vector<Ev> evs;
  for (OverlaySurface* s : live_) {
    if (s->handle() == vr::k_ulOverlayHandleInvalid) continue;
    vr::VREvent_t e;
    while (overlay_->PollNextOverlayEvent(s->handle(), &e, sizeof e)) evs.push_back({e, s});
  }
  std::stable_sort(evs.begin(), evs.end(),
                   [](const Ev& a, const Ev& b) { return a.e.eventAgeSeconds > b.e.eventAgeSeconds; });
  for (const Ev& ev : evs) {
    const vr::VREvent_t& e = ev.e;
    const OverlaySurface* s = ev.s;
    switch (e.eventType) {
      case vr::VREvent_MouseMove:
      case vr::VREvent_MouseButtonDown:
      case vr::VREvent_MouseButtonUp: {
        // Mouse co-ordinates are in GL space: 0,0 at the bottom left.
        mouse_.over = s->handle();
        mouse_.u = e.data.mouse.x / float(std::max(s->width, 1));
        mouse_.v = 1 - e.data.mouse.y / float(std::max(s->height, 1));
        if (kFlip) mouse_.v = 1 - mouse_.v;
        if (e.trackedDeviceIndex < vr::k_unMaxTrackedDeviceCount) mouse_.device = e.trackedDeviceIndex;
        mouse_.inside = true;
        if (e.eventType == vr::VREvent_MouseButtonDown) mouse_.buttons |= e.data.mouse.button;
        if (e.eventType == vr::VREvent_MouseButtonUp) mouse_.buttons &= ~e.data.mouse.button;
        moved_ = true;
        simPointer_ = false;
        break;
      }
      case vr::VREvent_FocusEnter:
        mouse_.over = s->handle();
        mouse_.inside = true;
        break;
      case vr::VREvent_FocusLeave:
        // A leave with a button still down: taken to mean the release
        // will not come (SteamVR is expected to keep a held press on the
        // overlay it started on until the release).
        if (mouse_.over == s->handle()) dropMouse();
        break;
      case vr::VREvent_ScrollSmooth:
      case vr::VREvent_ScrollDiscrete:
        wheel_ += e.data.scroll.ydelta;
        moved_ = true;
        break;
      default: break;
    }
  }
}

void OverlayFrontend::readActions(InputFrame& in, double now) {
  if (!input_ || actionSet_ == vr::k_ulInvalidActionSetHandle) return;
  // At normal priority the scene app keeps the buttons; see initInput for
  // the claim, a test only.
  bool claim = claimAlways_ || (claimHover_ && (mouse_.inside || hold_.on));
  if (claim != claimed_) {
    claimed_ = claim;
    LOGI("overlay input: %s (scene app %s)",
         claim ? "laser on Manatee, claiming the buttons" : "laser off Manatee, buttons go back", sceneApp_.c_str());
  }
  vr::VRActiveActionSet_t set{};
  set.ulActionSet = actionSet_;
  set.ulRestrictedToDevice = vr::k_ulInvalidInputValueHandle;
  set.nPriority = claim ? vr::k_nActionSetOverlayGlobalPriorityMin : 0;
  if (input_->UpdateActionState(&set, sizeof set, 1) != vr::VRInputError_None) {
    for (Button* b : {&accept_, &back_, &menu_, &stickClick_}) b->down = false;
    gripDown_[0] = gripDown_[1] = false;
    stick_ = {};
    return;
  }
  auto read = [&](Button& b) {
    vr::InputDigitalActionData_t d{};
    if (input_->GetDigitalActionData(b.handle, &d, sizeof d, vr::k_ulInvalidInputValueHandle) != vr::VRInputError_None)
      d = {};
    // Whether SteamVR gives the action to this app at all: with a scene
    // app running it may keep the buttons for itself.
    if (d.bActive != b.active || !b.logged) {
      b.logged = true;
      b.active = d.bActive;
      LOGI("overlay input: %s is %s (scene app %s, %s)", b.name, d.bActive ? "active" : "not active",
           sceneApp_.c_str(), claim ? "claimed" : "not claimed");
    }
    bool pressed = d.bActive && d.bState && !b.down;
    b.down = d.bActive && d.bState;
    if (pressed) {
      ++pressCount_;
      LOGI("overlay input: %s pressed, reached the overlay app (scene app %s)", b.name, sceneApp_.c_str());
    }
    return pressed;
  };
  if (read(accept_)) in.keys.push_back(NavKey::Accept);
  if (read(back_)) in.keys.push_back(NavKey::Back);
  if (read(menu_)) in.keys.push_back(NavKey::Menu);
  read(stickClick_);
  TapHold::Event ev = stickTap_.update(stickClick_.down, now);
  if (ev == TapHold::Event::Tap) in.keys.push_back(NavKey::PlayPause);
  if (ev == TapHold::Event::Hold) in.keys.push_back(NavKey::Recenter);
  // Grip, per hand: grabs the screen as in the OpenXR mode.
  for (int h = 0; h < 2; ++h) {
    vr::InputDigitalActionData_t d{};
    bool ok = input_->GetDigitalActionData(grab_, &d, sizeof d, handSource_[h]) == vr::VRInputError_None;
    bool down = ok && d.bActive && d.bState;
    if (down && !gripDown_[h]) {
      ++pressCount_;
      LOGI("overlay input: grip (%s) pressed, reached the overlay app (scene app %s)", h ? "right" : "left",
           sceneApp_.c_str());
    }
    gripDown_[h] = down;
  }
  vr::InputAnalogActionData_t a{};
  if (input_->GetAnalogActionData(navigate_, &a, sizeof a, vr::k_ulInvalidInputValueHandle) == vr::VRInputError_None &&
      a.bActive) {
    stick_ = {a.x, a.y};
    if (std::fabs(a.x) > 0.1f || std::fabs(a.y) > 0.1f) in.userActive = true;
  } else {
    stick_ = {};
  }
  if (a.bActive != navActive_ || !navLogged_) {
    navActive_ = a.bActive;
    navLogged_ = true;
    LOGI("overlay input: navigate (sticks) is %s (scene app %s)", a.bActive ? "active" : "not active",
         sceneApp_.c_str());
  }
  if (!in.keys.empty()) in.userActive = true;
}

Pose OverlayFrontend::devicePose(vr::TrackedDeviceIndex_t d, bool& valid) const {
  valid = d < vr::k_unMaxTrackedDeviceCount && poses_[d].bPoseIsValid;
  return valid ? fromMatrix(poses_[d].mDeviceToAbsoluteTracking) : Pose{};
}

void OverlayFrontend::dropMouse() {
  mouse_.inside = false;
  mouse_.buttons = 0;
  hold_.on = false;
}

InputFrame OverlayFrontend::readInput(double now, float dt) {
  InputFrame in;
  in.time = now;
  in.dt = dt;
  // Poses for when this frame reaches the display.
  system_->GetDeviceToAbsoluteTrackingPose(kUniverse, predictSeconds_, poses_, vr::k_unMaxTrackedDeviceCount);
  const vr::TrackedDevicePose_t& hp = poses_[vr::k_unTrackedDeviceIndex_Hmd];
  in.head = fromMatrix(hp.mDeviceToAbsoluteTracking);
  head_ = in.head;
  in.headOrientationValid = in.headPositionValid = hp.bPoseIsValid;
  in.headOrientationTracked = in.headPositionTracked = hp.bPoseIsValid && hp.eTrackingResult == vr::TrackingResult_Running_OK;

  readActions(in, now);

  // The laser: a mouse-like pointer from the controller (or the head)
  // through the point it touches, so the app's own hit test lands where
  // SteamVR's laser does. SteamVR draws the laser and its dot itself.
  PointerState p;
  p.id = 2;
  p.source = PointerSource::Mouse;
  p.drawRay = false;
  const SceneFrame& scene = app_->scene();
  const OverlaySurface* over = nullptr;
  float u = mouse_.u, v = mouse_.v;
  if (simPointer_) {
    for (const Layer& l : scene.layers)
      if (l.screen) over = dynamic_cast<const OverlaySurface*>(l.surface);
    u = simAim_.x;
    v = simAim_.y;
  } else if (mouse_.inside || mouse_.buttons || hold_.on) {
    for (const OverlaySurface* s : live_)
      if (s->handle() == mouse_.over && s->inScene && s->takesLaser()) over = s;
    // The overlay under the laser went away, hid or stopped taking the
    // laser: no release will come from it.
    if (!over) dropMouse();
  }
  bool select = simPointer_ ? simSelect_ : (mouse_.buttons & vr::VRMouseButton_Left) != 0;
  int gripHand = gripDown_[1] ? 1 : gripDown_[0] ? 0 : -1;
  bool grab = simPointer_ ? simGrab_
                          : gripHand >= 0 || (mouse_.buttons & (vr::VRMouseButton_Right | vr::VRMouseButton_Middle)) != 0;

  if (hold_.on && !select && !grab) hold_.on = false;
  if (hold_.on) {
    // While a button is held the ray stays fixed to the controller, as
    // it was at the press: mouse events lag the overlay as it moves, and
    // steering by them made drags shake.
    bool valid;
    Pose c = devicePose(hold_.device, valid);
    if (valid) {
      hold_.ray = {c.position, normalize(c.orientation.rotate(hold_.localDir))};
    }
    p.active = true;
    p.ray = hold_.ray;
  } else if (over) {
    Vec3 target = pointOn(over->layer, u, v);
    vr::TrackedDeviceIndex_t dev = mouse_.device;
    // Grip on the other hand grabs from that hand.
    if (gripHand >= 0) {
      vr::TrackedDeviceIndex_t g = system_->GetTrackedDeviceIndexForControllerRole(
          gripHand ? vr::TrackedControllerRole_RightHand : vr::TrackedControllerRole_LeftHand);
      if (g != vr::k_unTrackedDeviceIndexInvalid) dev = g;
    }
    bool valid = false;
    Pose c = simPointer_ || dev == vr::k_unTrackedDeviceIndex_Hmd ? Pose{} : devicePose(dev, valid);
    Vec3 origin = valid ? c.position : in.head.position;
    if (simPointer_) origin = over->layer.pose.transform({0.18f, -0.32f, 2.2f});
    if (length(target - origin) < 1e-3f) origin = in.head.position;
    p.active = true;
    p.ray = {origin, normalize(target - origin)};
    if ((select || grab) && valid) {
      hold_.on = true;
      hold_.device = dev;
      hold_.localDir = c.orientation.conjugate().rotate(p.ray.dir);
      hold_.ray = p.ray;
    }
  }
  p.select = select && p.active;
  p.grab = grab && p.active;
  // While grabbing, the stick pushes, pulls and resizes the screen as in
  // the OpenXR mode; otherwise it navigates. SteamVR's scroll events come
  // from the same stick, so they only count when the stick action is not
  // there.
  if (p.grab && navActive_) {
    p.stick = stick_;
    wheel_ = 0;
  } else {
    in.navStick = stick_;
  }
  p.push = wheel_;
  wheel_ = 0;
  if (moved_ || p.select || p.grab) in.userActive = true;
  moved_ = false;
  in.pointers.push_back(p);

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
  for (auto& [s, l] : layers) {
    s->place(*l, sort++, alpha, l->screen);
    if (s->moved) adoptScreenMove(*s);
  }
  presentCards(scene, sort, alpha);
  for (OverlaySurface* s : live_)
    if (!s->inScene) s->hide();

  if (void_ != vr::k_ulOverlayHandleInvalid) {
    float level = std::clamp(scene.voidLevel * alpha, 0.f, 1.f);
    if (level > 0.001f) {
      vr::HmdMatrix34_t m = toMatrix(head_ * Pose{{0, 0, -kVoidDistance}, {}});
      overlay_->SetOverlayTransformAbsolute(void_, kUniverse, &m);
    }
    if (level != voidShown_) {
      if (level > 0.001f) {
        overlay_->SetOverlayAlpha(void_, level);
        if (voidShown_ <= 0.001f) overlay_->ShowOverlay(void_);
      } else {
        overlay_->HideOverlay(void_);
      }
      LOGI("overlay void: %d%%", int(std::lround(level * 100)));
      voidShown_ = level;
    }
  }
}

// SteamVR moved the screen's overlay: the app takes it as the screen's
// new place.
void OverlayFrontend::adoptScreenMove(OverlaySurface& s) {
  Pose p = fromMatrix(s.movedTo);
  if (s.movedOrigin == vr::TrackingUniverseStanding && kUniverse == vr::TrackingUniverseSeated) {
    Pose seatedToStanding = fromMatrix(system_->GetSeatedZeroPoseToStandingAbsoluteTrackingPose());
    p = seatedToStanding.inverse() * p;
  } else if (s.movedOrigin != kUniverse) {
    return;
  }
  app_->screenMovedTo(p.position);
}

// Corner handles and the grab bar as small overlays on top of the layers,
// so the laser can take them. Rays and cursors are left out: SteamVR draws
// its own laser and dot. A card's texture is drawn again only when what it
// shows changed.
void OverlayFrontend::presentCards(const SceneFrame& scene, uint32_t& sort, float alpha) {
  Vec3 eye = head_.position;
  std::vector<OverlayCard> cards;
  for (OverlayCard& c : overlayCards(scene.overlay, eye)) {
    if (c.shapes.empty() || c.shapes[0]->kind == OverlayShape::Kind::Ray ||
        c.shapes[0]->kind == OverlayShape::Kind::Disc || c.shapes[0]->group < 0)
      continue;
    // Thin shapes are hard to hit with the laser: the card reaches a bit
    // past them.
    float pad = std::max(length(c.pose.position - eye), 0.4f) * 0.012f;
    c.half.x += pad;
    c.half.y += pad;
    cards.push_back(std::move(c));
  }
  uint32_t base = sort;
  sort += 9;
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
    // A fixed sort order for each handle, after the layers.
    uint32_t order = group < 10 ? uint32_t(group) : group < 100 ? 4 + uint32_t(group - 10) : 8;
    o.place(l, base + std::min(order, 8u), alpha);
  }
}

void OverlayFrontend::shutdown() {
  cards_.clear();
  if (app_) {
    app_->shutdown();
    app_.reset();
  }
  if (overlay_ && void_ != vr::k_ulOverlayHandleInvalid) overlay_->DestroyOverlay(void_);
  void_ = vr::k_ulOverlayHandleInvalid;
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
  initVoid();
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
    pollOverlayEvents();
    double now = std::chrono::duration<double>(Clock::now() - start).count();
    float dt = last > 0 ? float(now - last) : 0.f;
    last = now;
    script_.step(now, *this);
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
