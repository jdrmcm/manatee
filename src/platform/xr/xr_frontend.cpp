// OpenXR front end. The video screen and UI panels go to the compositor as
// quad or cylinder layers, so it samples them once. The projection layer
// holds the environment and anything the runtime cannot show as a layer
// (curved screens without XR_KHR_composition_layer_cylinder). Rays, cursors
// and handles go out as small quad layers after all the others, so they show
// on top of the panels and the screen (see scene/overlay_cards.h).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "app/script.h"
#include "core/log.h"
#include "gfx/png_writer.h"
#include "gfx/scene_renderer.h"
#include "input/gestures.h"
#include "input/tracking_sim.h"
#include "platform/frontend.h"
#include "platform/xr/graphics_binding.h"
#include "scene/overlay_cards.h"
#include "video/display_rate.h"

namespace mt {

namespace {

#define XR_CHECK(call)                                                   \
  do {                                                                   \
    XrResult r_ = (call);                                                \
    if (XR_FAILED(r_)) {                                                 \
      LOGE("%s failed: %d", #call, int(r_));                             \
      return false;                                                      \
    }                                                                    \
  } while (0)

Pose toPose(const XrPosef& p) {
  return {{p.position.x, p.position.y, p.position.z},
          {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}};
}
XrPosef toXr(const Pose& p) {
  XrPosef o;
  o.position = {p.position.x, p.position.y, p.position.z};
  o.orientation = {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w};
  return o;
}

// Content images (video, browser, panels) go to the compositor one frame
// after they are drawn, once the GPU has finished them: a fence is set when
// drawing ends and the image is released at the start of the next frame
// (waiting there if the GPU is still busy). Released at once, an image the
// GPU had not finished could be shown with its old content, a picture from
// a few frames earlier, unless the runtime's GL to Vulkan sync holds the
// compositor back, which is not relied on.
// MANATEE_XR_RELEASE=now releases at once instead, to compare.
const bool kReleaseNextFrame = [] {
  const char* v = std::getenv("MANATEE_XR_RELEASE");
  return !(v && std::strcmp(v, "now") == 0);
}();

// One OpenXR swapchain with a framebuffer per image.
struct Swapchain {
  XrSwapchain handle = XR_NULL_HANDLE;
  int width = 0, height = 0;
  std::vector<std::unique_ptr<RenderTarget>> targets;
  uint32_t current = 0;
  bool acquired = false;  // current is held by the app
  bool released = false;  // at least one image went to the compositor
  uint32_t shown = 0;     // the image released last
  uint64_t acquires = 0, releases = 0;
  double waitMs = 0;      // GPU wait before the last release

  bool create(XrSession session, XrGraphicsBinding& gfx, int64_t format, int w, int h, XrSwapchainUsageFlags usage) {
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = usage;
    ci.format = format;
    ci.sampleCount = 1;
    ci.width = uint32_t(w);
    ci.height = uint32_t(h);
    ci.faceCount = 1;
    ci.arraySize = 1;
    ci.mipCount = 1;
    XR_CHECK(xrCreateSwapchain(session, &ci, &handle));
    width = w;
    height = h;
    for (GLuint tex : gfx.swapchainImages(handle)) {
      auto rt = std::make_unique<RenderTarget>();
      if (!rt->wrap(tex, w, h)) return false;
      targets.push_back(std::move(rt));
    }
    return true;
  }
  const RenderTarget* acquire() {
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(xrAcquireSwapchainImage(handle, &ai, &current))) return nullptr;
    acquired = true;
    ++acquires;
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    if (XR_FAILED(xrWaitSwapchainImage(handle, &wi))) return nullptr;
    return targets[current].get();
  }
  void release() {
    if (!acquired) return;
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    xrReleaseSwapchainImage(handle, &ri);
    acquired = false;
    ++releases;
    released = true;
    shown = current;
  }
  void destroy() {
    targets.clear();
    if (handle) xrDestroySwapchain(handle);
    handle = XR_NULL_HANDLE;
  }
};

class SwapchainSurface : public Surface {
 public:
  SwapchainSurface(Swapchain sc, std::vector<SwapchainSurface*>* live) : sc_(std::move(sc)), live_(live) {
    width = sc_.width;
    height = sc_.height;
    live_->push_back(this);
  }
  ~SwapchainSurface() override {
    settle();
    live_->erase(std::find(live_->begin(), live_->end(), this));
    sc_.destroy();
  }
  const RenderTarget& begin() override {
    settle();  // drawn twice in one frame: the first one goes out now
    const RenderTarget* t = sc_.acquire();
    return t ? *t : dummy_;
  }
  void end() override {
    if (!sc_.acquired) return;
    if (!kReleaseNextFrame) {
      sc_.waitMs = 0;
      sc_.release();
      return;
    }
    fence_ = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
  }
  // Releases an image drawn earlier, waiting for the GPU to finish it.
  void settle() {
    if (!fence_) return;
    double t0 = uptimeMs();
    glClientWaitSync(fence_, GL_SYNC_FLUSH_COMMANDS_BIT, 200'000'000);
    glDeleteSync(fence_);
    fence_ = nullptr;
    sc_.waitMs = uptimeMs() - t0;
    sc_.release();
  }
  GLuint sampleTexture() const override { return 0; }
  int imageIndex() const override { return int(sc_.current); }
  GLuint shownTexture() const override {
    return sc_.released && sc_.shown < sc_.targets.size() ? sc_.targets[sc_.shown]->texture() : 0;
  }
  Swapchain& swapchain() { return sc_; }

 private:
  Swapchain sc_;
  std::vector<SwapchainSurface*>* live_;
  GLsync fence_ = nullptr;
  RenderTarget dummy_;
};

// Plain texture for content the app draws into the projection view itself.
class TextureSurface : public Surface {
 public:
  TextureSurface(int w, int h) {
    width = w;
    height = h;
    rt_.create(w, h, GL_SRGB8_ALPHA8);
  }
  const RenderTarget& begin() override { return rt_; }
  void end() override {}
  GLuint sampleTexture() const override { return rt_.texture(); }

 private:
  RenderTarget rt_;
};

enum Hand { kLeft = 0, kRight = 1 };

class XrFrontend : public SurfaceFactory, public ScriptHost {
 public:
  explicit XrFrontend(const FrontendOptions& o) : opts_(o) { opts_.app.video.timed = true; }
  ~XrFrontend() override { teardown(); }
  int run();

  std::unique_ptr<Surface> createSurface(int w, int h, bool sampled, const char* name) override {
    if (sampled) return std::make_unique<TextureSurface>(w, h);
    Swapchain sc;
    if (!sc.create(session_, *gfx_, colorFormat_, w, h,
                   XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT)) {
      LOGE("swapchain for %s failed", name);
      return std::make_unique<TextureSurface>(w, h);
    }
    return std::make_unique<SwapchainSurface>(std::move(sc), &liveSurfaces_);
  }
  bool supportsCylinderLayers() const override { return hasCylinder_; }
  bool supportsPassthrough() const override { return hasAlphaBlend_; }

  // Scripts in XR mode drive keys, timing and stats. Pointer commands
  // (point, move, down, up, click, stick, pstick) take over the right hand
  // with a simulated controller, fed in after the OpenXR action read, so
  // the rest of the input path is the real one; `fault` changes the head's
  // flags the same way. This works while the headset is idle.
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
  void scriptStick(float x, float y) override {
    simPointer_ = true;
    simStick_ = {x, y};
  }
  void scriptPointerStick(float x, float y) override { scriptStick(x, y); }
  void scriptJitter(float deg) override { jitter_ = deg; }
  void scriptFault(const std::vector<std::string>& a) override {
    if (!a.empty() && !trackingSim_.command(a, lastNow_)) LOGW("script: unknown fault %s", a[0].c_str());
  }
  void scriptHead(float, float) override {}
  // A flat picture of what goes to the compositor: the projection layer
  // and every quad or cylinder layer, drawn from the head.
  void scriptScreenshot(const std::string& path) override { shotPath_ = path; }
  void scriptText(const std::string&) override {}
  void scriptPerf(bool) override {}
  void scriptQuit() override { quit_ = true; }
  // `session focused` treats the session as focused whatever the runtime
  // says (input reaches the app with the headset idle); `session auto`
  // follows the runtime again.
  void scriptSession(const std::string& state) override {
    if (state == "lost") sessionLost_ = true;
    forceFocus_ = state == "focused";
    applyLifecycle();
  }
  App& scriptApp() override { return *app_; }

 private:
  bool createInstance();
  bool createSession();
  bool createActions();
  bool createViewSwapchains();
  bool startAll(const ResumeState& resume);
  void pollEvents();
  bool frame();
  InputFrame readInput(XrTime time, float dt);
  void teardown();
  void updateRefreshRate(double now);
  void applyLifecycle();
  void logInteractionProfiles();
  void captureFlat(const XrView& eye);
  void followDisplayPeriod(XrDuration period);

  bool hasExt(const char* name) const { return available_.count(name) != 0; }

  FrontendOptions opts_;
  std::unique_ptr<App> app_;
  SceneRenderer renderer_;
  ScriptRunner script_;
  std::unique_ptr<XrGraphicsBinding> gfx_;

  std::map<std::string, uint32_t> available_;
  XrInstance instance_ = XR_NULL_HANDLE;
  XrSystemId system_ = XR_NULL_SYSTEM_ID;
  XrSession session_ = XR_NULL_HANDLE;
  XrSpace local_ = XR_NULL_HANDLE, view_ = XR_NULL_HANDLE;
  Vec3 eyeL_, eyeR_;  // each eye in VIEW space, as last logged
  bool eyesLogged_ = false;
  XrSessionState state_ = XR_SESSION_STATE_UNKNOWN;
  bool running_ = false, quit_ = false, sessionLost_ = false;
  bool hasCylinder_ = false, hasHandInteraction_ = false, hasFrameController_ = false;
  bool hasRefreshRate_ = false;
  int64_t colorFormat_ = 0;
  // OPAQUE when offered (else the runtime's first mode); ALPHA_BLEND while
  // the environment fades to the real world, when offered.
  XrEnvironmentBlendMode opaqueMode_ = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  bool hasAlphaBlend_ = false;
  // XR_FB_display_refresh_rate
  PFN_xrEnumerateDisplayRefreshRatesFB enumRates_ = nullptr;
  PFN_xrGetDisplayRefreshRateFB getRate_ = nullptr;
  PFN_xrRequestDisplayRefreshRateFB requestRate_ = nullptr;
  std::vector<float> rates_;
  PFN_xrConvertTimeToTimespecTimeKHR toTimespec_ = nullptr;
  float rate_ = 0, requested_ = 0;
  double nextRateCheck_ = 0;

  std::vector<XrViewConfigurationView> viewConfigs_;
  Swapchain eye_[2];
  std::vector<SwapchainSurface*> liveSurfaces_;
  // Rays, cursors and handles, one cell each, shown as quad layers.
  static constexpr int kAtlas = 512;
  Swapchain overlayAtlas_;
  uint32_t maxLayers_ = 16;
  bool overlayOff_ = false;  // the runtime refused them once

  XrActionSet actionSet_ = XR_NULL_HANDLE;
  XrAction aim_ = XR_NULL_HANDLE, select_ = XR_NULL_HANDLE, grab_ = XR_NULL_HANDLE, stick_ = XR_NULL_HANDLE;
  XrAction accept_ = XR_NULL_HANDLE, back_ = XR_NULL_HANDLE, menu_ = XR_NULL_HANDLE;
  XrAction stickClick_ = XR_NULL_HANDLE, tilt_ = XR_NULL_HANDLE, haptic_ = XR_NULL_HANDLE;
  // Stick click: a tap plays or pauses, a hold recenters. Menu opens the
  // controls when pressed.
  TapHold stickTap_[2] = {TapHold(0.6), TapHold(0.6)};
  bool menuWas_ = false;
  XrPath hands_[2] = {XR_NULL_PATH, XR_NULL_PATH};
  XrSpace aimSpace_[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
  bool handIsTracked_[2] = {false, false};
  bool buttonWas_[16] = {};

  std::vector<NavKey> scriptKeys_;
  bool forceFocus_ = false;
  bool simPointer_ = false, simSelect_ = false, simGrab_ = false;
  Vec2 simAim_{0.5f, 0.5f}, simStick_, simSize_;
  Pose simScreen_;
  float jitter_ = 0;
  uint32_t noise_ = 12345;
  TrackingSim trackingSim_;
  double lastNow_ = 0;
  XrTime lastTime_ = 0;
  uint64_t frames_ = 0;
  // The runtime's frame period, when it disagrees with the rate it reports.
  int periodMismatch_ = 0;
  bool ratesWrong_ = false;  // then the offered list is not trusted either
  // MANATEE_XR_RENDER=always: draw and submit even when the runtime says
  // shouldRender is false (headset idle), so test runs take the worn path.
  bool renderAlways_ = [] {
    const char* v = std::getenv("MANATEE_XR_RENDER");
    return v && std::strcmp(v, "always") == 0;
  }();
  XrTime firstTime_ = 0;
  uint64_t logAcq_ = 0, logRel_ = 0;
  std::string shotPath_;
  RenderTarget shotScene_, shotOut_;
};

const char* stateName(XrSessionState s) {
  switch (s) {
    case XR_SESSION_STATE_IDLE: return "IDLE";
    case XR_SESSION_STATE_READY: return "READY";
    case XR_SESSION_STATE_SYNCHRONIZED: return "SYNCHRONIZED";
    case XR_SESSION_STATE_VISIBLE: return "VISIBLE";
    case XR_SESSION_STATE_FOCUSED: return "FOCUSED";
    case XR_SESSION_STATE_STOPPING: return "STOPPING";
    case XR_SESSION_STATE_LOSS_PENDING: return "LOSS_PENDING";
    case XR_SESSION_STATE_EXITING: return "EXITING";
    default: return "UNKNOWN";
  }
}

bool XrFrontend::createInstance() {
  uint32_t n = 0;
  xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr);
  std::vector<XrExtensionProperties> props(n, {XR_TYPE_EXTENSION_PROPERTIES});
  xrEnumerateInstanceExtensionProperties(nullptr, n, &n, props.data());
  for (auto& p : props) available_[p.extensionName] = p.extensionVersion;

  gfx_ = makeEglBinding(opts_.gles);
  std::vector<std::string> want = gfx_->requiredExtensions();
  for (auto& e : want)
    if (!hasExt(e.c_str())) {
      LOGE("runtime lacks %s", e.c_str());
      return false;
    }
  hasCylinder_ = hasExt(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
  hasHandInteraction_ = hasExt("XR_EXT_hand_interaction");
  hasFrameController_ = hasExt("XR_VALVE_frame_controller_interaction");
  hasRefreshRate_ = hasExt(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
  if (hasRefreshRate_) want.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
  bool timespec = hasExt(XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME);
  if (timespec) want.push_back(XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME);
  if (hasCylinder_) want.push_back(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
  if (hasHandInteraction_) want.push_back("XR_EXT_hand_interaction");
  if (hasFrameController_) want.push_back("XR_VALVE_frame_controller_interaction");
  LOGI("cylinder layers: %s, hand interaction: %s, Frame controller profile: %s, refresh rates: %s",
       hasCylinder_ ? "yes" : "no", hasHandInteraction_ ? "yes" : "no", hasFrameController_ ? "yes" : "no",
       hasRefreshRate_ ? "yes" : "no");

  std::vector<const char*> names;
  for (auto& e : want) names.push_back(e.c_str());
  XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
  std::strncpy(ci.applicationInfo.applicationName, "manatee", XR_MAX_APPLICATION_NAME_SIZE - 1);
  ci.applicationInfo.applicationVersion = 1;
  std::strncpy(ci.applicationInfo.engineName, "manatee", XR_MAX_ENGINE_NAME_SIZE - 1);
  ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
  ci.enabledExtensionCount = uint32_t(names.size());
  ci.enabledExtensionNames = names.data();
  XR_CHECK(xrCreateInstance(&ci, &instance_));

  XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
  xrGetInstanceProperties(instance_, &ip);
  LOGI("OpenXR runtime %s %u.%u.%u", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion),
       XR_VERSION_MINOR(ip.runtimeVersion), XR_VERSION_PATCH(ip.runtimeVersion));

  XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};
  si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  XR_CHECK(xrGetSystem(instance_, &si, &system_));
  XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
  if (XR_SUCCEEDED(xrGetSystemProperties(instance_, system_, &sp))) {
    maxLayers_ = std::max(sp.graphicsProperties.maxLayerCount, 2u);
    LOGI("system %s, at most %u layers", sp.systemName, maxLayers_);
  }

  uint32_t bn = 0;
  xrEnumerateEnvironmentBlendModes(instance_, system_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &bn, nullptr);
  std::vector<XrEnvironmentBlendMode> modes(bn);
  xrEnumerateEnvironmentBlendModes(instance_, system_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, bn, &bn,
                                   modes.data());
  // Passthrough is the ALPHA_BLEND blend mode; without it the Passthrough
  // environment and peek are hidden.
  hasAlphaBlend_ = false;
  bool hasOpaque = false;
  for (auto m : modes) {
    hasAlphaBlend_ |= m == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
    hasOpaque |= m == XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  }
  if (!hasOpaque && !modes.empty()) opaqueMode_ = modes[0];
  LOGI("blend modes: %u, alpha blend (passthrough): %s", bn, hasAlphaBlend_ ? "yes" : "no");
  toTimespec_ = nullptr;
  if (timespec)
    xrGetInstanceProcAddr(instance_, "xrConvertTimeToTimespecTimeKHR", reinterpret_cast<PFN_xrVoidFunction*>(&toTimespec_));
  LOGI("XrTime to CLOCK_MONOTONIC: %s", toTimespec_ ? "XR_KHR_convert_timespec_time" : "taken as the same clock");
  if (hasRefreshRate_) {
    xrGetInstanceProcAddr(instance_, "xrEnumerateDisplayRefreshRatesFB",
                          reinterpret_cast<PFN_xrVoidFunction*>(&enumRates_));
    xrGetInstanceProcAddr(instance_, "xrGetDisplayRefreshRateFB", reinterpret_cast<PFN_xrVoidFunction*>(&getRate_));
    xrGetInstanceProcAddr(instance_, "xrRequestDisplayRefreshRateFB",
                          reinterpret_cast<PFN_xrVoidFunction*>(&requestRate_));
  }
  return true;
}

bool XrFrontend::createSession() {
  if (!gfx_->init(instance_, system_)) return false;
  if (!gl::load(gfx_->procLoader())) return false;
  XrSessionCreateInfo ci{XR_TYPE_SESSION_CREATE_INFO};
  ci.next = gfx_->sessionBinding();
  ci.systemId = system_;
  XR_CHECK(xrCreateSession(instance_, &ci, &session_));

  XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  rs.poseInReferenceSpace.orientation.w = 1;
  rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
  XR_CHECK(xrCreateReferenceSpace(session_, &rs, &local_));
  rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
  XR_CHECK(xrCreateReferenceSpace(session_, &rs, &view_));

  uint32_t fn = 0;
  xrEnumerateSwapchainFormats(session_, 0, &fn, nullptr);
  std::vector<int64_t> formats(fn);
  xrEnumerateSwapchainFormats(session_, fn, &fn, formats.data());
  colorFormat_ = gfx_->chooseColorFormat(formats);
  if (!colorFormat_) {
    LOGE("runtime offers no sRGB RGBA8 swapchain format");
    return false;
  }
  rates_.clear();
  if (enumRates_ && getRate_) {
    uint32_t rn = 0;
    if (XR_SUCCEEDED(enumRates_(session_, 0, &rn, nullptr)) && rn > 0) {
      rates_.resize(rn);
      enumRates_(session_, rn, &rn, rates_.data());
    }
    getRate_(session_, &rate_);
    std::string list;
    for (float r : rates_) list += " " + std::to_string(int(std::lround(r)));
    LOGI("display refresh %.1f Hz, offered:%s", rate_, list.c_str());
  }
  return true;
}

bool XrFrontend::createActions() {
  XrActionSetCreateInfo as{XR_TYPE_ACTION_SET_CREATE_INFO};
  std::strcpy(as.actionSetName, "player");
  std::strcpy(as.localizedActionSetName, "Player");
  XR_CHECK(xrCreateActionSet(instance_, &as, &actionSet_));
  xrStringToPath(instance_, "/user/hand/left", &hands_[kLeft]);
  xrStringToPath(instance_, "/user/hand/right", &hands_[kRight]);

  auto make = [&](XrAction& a, const char* name, const char* label, XrActionType type, bool perHand) {
    XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
    ci.actionType = type;
    std::strcpy(ci.actionName, name);
    std::strcpy(ci.localizedActionName, label);
    if (perHand) {
      ci.countSubactionPaths = 2;
      ci.subactionPaths = hands_;
    }
    return XR_SUCCEEDED(xrCreateAction(actionSet_, &ci, &a));
  };
  bool ok = make(aim_, "aim", "Aim", XR_ACTION_TYPE_POSE_INPUT, true) &&
            make(select_, "select", "Select", XR_ACTION_TYPE_FLOAT_INPUT, true) &&
            make(grab_, "grab", "Grab screen", XR_ACTION_TYPE_FLOAT_INPUT, true) &&
            make(stick_, "stick", "Navigate", XR_ACTION_TYPE_VECTOR2F_INPUT, true) &&
            make(accept_, "accept", "Accept", XR_ACTION_TYPE_BOOLEAN_INPUT, false) &&
            make(back_, "back", "Back", XR_ACTION_TYPE_BOOLEAN_INPUT, false) &&
            make(menu_, "menu", "Controls", XR_ACTION_TYPE_BOOLEAN_INPUT, false) &&
            make(stickClick_, "stick_click", "Play or pause, hold to recenter", XR_ACTION_TYPE_BOOLEAN_INPUT, true) &&
            make(tilt_, "ray_tilt", "Tilt the ray up or back", XR_ACTION_TYPE_BOOLEAN_INPUT, false) &&
            make(haptic_, "haptic", "Ticks", XR_ACTION_TYPE_VIBRATION_OUTPUT, true);
  if (!ok) {
    LOGE("xrCreateAction failed");
    return false;
  }

  auto suggest = [&](const char* profile, std::vector<std::pair<XrAction, const char*>> binds) {
    std::vector<XrActionSuggestedBinding> sb;
    for (auto& [action, path] : binds) {
      XrPath p;
      if (XR_FAILED(xrStringToPath(instance_, path, &p))) continue;
      sb.push_back({action, p});
    }
    XrPath prof;
    xrStringToPath(instance_, profile, &prof);
    XrInteractionProfileSuggestedBinding s{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    s.interactionProfile = prof;
    s.countSuggestedBindings = uint32_t(sb.size());
    s.suggestedBindings = sb.data();
    XrResult r = xrSuggestInteractionProfileBindings(instance_, &s);
    if (XR_FAILED(r)) LOGW("bindings for %s rejected: %d", profile, int(r));
    return XR_SUCCEEDED(r);
  };

  // Shared by the controller profiles.
  auto both = [](std::vector<std::pair<XrAction, const char*>>& v, XrAction a, const char* left, const char* right) {
    v.push_back({a, left});
    v.push_back({a, right});
  };

  // Either hand alone is enough: trigger, squeeze, stick (click: tap plays
  // or pauses, hold recenters), Back and Menu. Ticks go to the hand's
  // haptic output.
  // The Frame's two hands mirror each other: the left d-pad sits where the
  // right face buttons do, the view button where the menu button does.
  // X, d-pad right, menu and view are free.
  if (hasFrameController_) {
    std::vector<std::pair<XrAction, const char*>> b;
    both(b, aim_, "/user/hand/left/input/aim/pose", "/user/hand/right/input/aim/pose");
    both(b, select_, "/user/hand/left/input/trigger/value", "/user/hand/right/input/trigger/value");
    both(b, grab_, "/user/hand/left/input/squeeze/value", "/user/hand/right/input/squeeze/value");
    both(b, stick_, "/user/hand/left/input/thumbstick", "/user/hand/right/input/thumbstick");
    both(b, stickClick_, "/user/hand/left/input/thumbstick/click", "/user/hand/right/input/thumbstick/click");
    b.push_back({accept_, "/user/hand/right/input/a/click"});
    b.push_back({accept_, "/user/hand/left/input/dpad_down/click"});
    b.push_back({back_, "/user/hand/right/input/b/click"});
    b.push_back({back_, "/user/hand/left/input/dpad_left/click"});
    b.push_back({menu_, "/user/hand/right/input/y/click"});
    b.push_back({menu_, "/user/hand/left/input/dpad_up/click"});
    b.push_back({tilt_, "/user/hand/right/input/bumper/click"});
    b.push_back({tilt_, "/user/hand/left/input/bumper/click"});
    both(b, haptic_, "/user/hand/left/output/haptic", "/user/hand/right/output/haptic");
    // Valve's input page leaves Y out of the right hand; SteamVR's profile
    // has it. A runtime that refuses one path refuses the whole profile, so
    // try again without Y (Menu then stays on the left d-pad), then without
    // the haptic outputs too.
    const char* frame = "/interaction_profiles/valve/frame_controller_valve";
    if (!suggest(frame, b)) {
      std::erase_if(b, [](auto& e) { return std::strcmp(e.second, "/user/hand/right/input/y/click") == 0; });
      if (!suggest(frame, b)) {
        std::erase_if(b, [](auto& e) { return std::strstr(e.second, "/output/haptic") != nullptr; });
        suggest(frame, b);
      }
    }
  }
  {
    std::vector<std::pair<XrAction, const char*>> b;
    both(b, aim_, "/user/hand/left/input/aim/pose", "/user/hand/right/input/aim/pose");
    both(b, select_, "/user/hand/left/input/trigger/value", "/user/hand/right/input/trigger/value");
    both(b, grab_, "/user/hand/left/input/squeeze/force", "/user/hand/right/input/squeeze/force");
    both(b, stick_, "/user/hand/left/input/thumbstick", "/user/hand/right/input/thumbstick");
    both(b, stickClick_, "/user/hand/left/input/thumbstick/click", "/user/hand/right/input/thumbstick/click");
    b.push_back({accept_, "/user/hand/right/input/a/click"});
    b.push_back({back_, "/user/hand/right/input/b/click"});
    b.push_back({menu_, "/user/hand/left/input/b/click"});
    b.push_back({back_, "/user/hand/left/input/a/click"});
    both(b, haptic_, "/user/hand/left/output/haptic", "/user/hand/right/output/haptic");
    suggest("/interaction_profiles/valve/index_controller", b);
  }
  {
    std::vector<std::pair<XrAction, const char*>> b;
    both(b, aim_, "/user/hand/left/input/aim/pose", "/user/hand/right/input/aim/pose");
    both(b, select_, "/user/hand/left/input/trigger/value", "/user/hand/right/input/trigger/value");
    both(b, grab_, "/user/hand/left/input/squeeze/value", "/user/hand/right/input/squeeze/value");
    both(b, stick_, "/user/hand/left/input/thumbstick", "/user/hand/right/input/thumbstick");
    both(b, stickClick_, "/user/hand/left/input/thumbstick/click", "/user/hand/right/input/thumbstick/click");
    b.push_back({accept_, "/user/hand/right/input/a/click"});
    b.push_back({back_, "/user/hand/right/input/b/click"});
    b.push_back({back_, "/user/hand/left/input/y/click"});
    b.push_back({menu_, "/user/hand/left/input/menu/click"});
    both(b, haptic_, "/user/hand/left/output/haptic", "/user/hand/right/output/haptic");
    suggest("/interaction_profiles/oculus/touch_controller", b);
  }
  {
    std::vector<std::pair<XrAction, const char*>> b;
    both(b, aim_, "/user/hand/left/input/aim/pose", "/user/hand/right/input/aim/pose");
    both(b, select_, "/user/hand/left/input/select/click", "/user/hand/right/input/select/click");
    b.push_back({menu_, "/user/hand/left/input/menu/click"});
    b.push_back({back_, "/user/hand/right/input/menu/click"});
    suggest("/interaction_profiles/khr/simple_controller", b);
  }
  if (hasHandInteraction_) {
    // Hands: pinch is select, a full grasp grabs the screen.
    std::vector<std::pair<XrAction, const char*>> b;
    both(b, aim_, "/user/hand/left/input/aim/pose", "/user/hand/right/input/aim/pose");
    both(b, select_, "/user/hand/left/input/pinch_ext/value", "/user/hand/right/input/pinch_ext/value");
    both(b, grab_, "/user/hand/left/input/grasp_ext/value", "/user/hand/right/input/grasp_ext/value");
    suggest("/interaction_profiles/ext/hand_interaction_ext", b);
  }

  for (int h = 0; h < 2; ++h) {
    XrActionSpaceCreateInfo sc{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    sc.action = aim_;
    sc.subactionPath = hands_[h];
    sc.poseInActionSpace.orientation.w = 1;
    XR_CHECK(xrCreateActionSpace(session_, &sc, &aimSpace_[h]));
  }
  XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
  at.countActionSets = 1;
  at.actionSets = &actionSet_;
  XR_CHECK(xrAttachSessionActionSets(session_, &at));
  return true;
}

bool XrFrontend::createViewSwapchains() {
  uint32_t n = 0;
  xrEnumerateViewConfigurationViews(instance_, system_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, nullptr);
  viewConfigs_.assign(n, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
  xrEnumerateViewConfigurationViews(instance_, system_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, n, &n,
                                    viewConfigs_.data());
  if (n != 2) {
    LOGE("expected 2 views, got %u", n);
    return false;
  }
  for (int e = 0; e < 2; ++e) {
    int w = int(viewConfigs_[e].recommendedImageRectWidth), h = int(viewConfigs_[e].recommendedImageRectHeight);
    LOGI("eye %d: %dx%d", e, w, h);
    if (!eye_[e].create(session_, *gfx_, colorFormat_, w, h, XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT)) return false;
  }
  return overlayAtlas_.create(session_, *gfx_, colorFormat_, kAtlas, kAtlas, XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT);
}

void XrFrontend::pollEvents() {
  XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
  while (xrPollEvent(instance_, &ev) == XR_SUCCESS) {
    switch (ev.type) {
      case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING: sessionLost_ = true; break;
      case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
        auto* sc = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
        state_ = sc->state;
        LOGI("session state %s at %.1f s", stateName(state_), uptimeMs() / 1000.0);
        if (state_ == XR_SESSION_STATE_READY) {
          XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
          bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
          XrResult r = xrBeginSession(session_, &bi);
          if (XR_SUCCEEDED(r))
            running_ = true;
          else
            LOGE("xrBeginSession failed: %d", int(r));
        } else if (state_ == XR_SESSION_STATE_STOPPING) {
          XrResult r = xrEndSession(session_);
          if (XR_FAILED(r)) LOGE("xrEndSession failed: %d", int(r));
          running_ = false;
        } else if (state_ == XR_SESSION_STATE_LOSS_PENDING) {
          sessionLost_ = true;
        } else if (state_ == XR_SESSION_STATE_EXITING) {
          quit_ = true;
        }
        applyLifecycle();
        break;
      }
      case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED: logInteractionProfiles(); break;
      case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING:
        // The runtime recentered LOCAL space; follow it.
        if (app_) app_->recenter(true);
        break;
      case XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB: {
        auto* rc = reinterpret_cast<XrEventDataDisplayRefreshRateChangedFB*>(&ev);
        rate_ = rc->toDisplayRefreshRate;
        LOGI("display refresh now %.1f Hz", rate_);
        if (app_) app_->setDisplayRate(rate_);
        break;
      }
      default: break;
    }
    ev = {XR_TYPE_EVENT_DATA_BUFFER};
  }
}

void XrFrontend::logInteractionProfiles() {
  for (int h = 0; h < 2; ++h) {
    XrInteractionProfileState prof{XR_TYPE_INTERACTION_PROFILE_STATE};
    char path[XR_MAX_PATH_LENGTH] = "none";
    uint32_t len = 0;
    if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(session_, hands_[h], &prof)) &&
        prof.interactionProfile != XR_NULL_PATH)
      xrPathToString(instance_, prof.interactionProfile, sizeof path, &len, path);
    LOGI("interaction profile %s: %s", h == kLeft ? "left" : "right", path);
  }
}

// Draws the scene as the compositor would show it, from one eye with a
// wider field, then reads it back to a PNG.
void XrFrontend::captureFlat(const XrView& eye) {
  const int w = 1600, h = 1000;
  if (!shotScene_.valid()) {
    shotScene_.create(w, h, GL_SRGB8_ALPHA8);
    shotOut_.create(w, h, GL_RGBA8);
  }
  float halfY = 0.75f, halfX = std::atan(std::tan(halfY) * float(w) / float(h));
  Pose pose = toPose(eye.pose);
  // Scripted runs with the headset off: look at the screen, whatever way
  // the idle headset points.
  if (simPointer_) {
    Pose sp = app_->scriptScreenPose();
    pose.orientation = lookRotation(sp.position - pose.position, {0, 1, 0});
  }
  Mat4 view = Mat4::view(pose);
  Mat4 pm = Mat4::projection(-halfX, halfX, halfY, -halfY, 0.05f, 200.0f);
  shotScene_.bind();
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  gl::enableSrgbWrite(true);
  renderer_.setDrawShown(true);
  renderer_.drawView(app_->scene(), view, pm, pose.position, true);
  renderer_.setDrawShown(false);
  renderer_.fade(app_->scene().shown);
  gl::enableSrgbWrite(false);
  shotOut_.bind();
  renderer_.encodeToDisplay(shotScene_.texture());
  std::vector<uint8_t> px(size_t(w) * h * 4), flipped(px.size());
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  for (int y = 0; y < h; ++y)
    std::copy_n(&px[size_t(h - 1 - y) * w * 4], size_t(w) * 4, &flipped[size_t(y) * w * 4]);
  for (size_t i = 3; i < flipped.size(); i += 4) flipped[i] = 255;
  if (writePng(shotPath_, w, h, flipped))
    LOGI("screenshot %s", shotPath_.c_str());
  else
    LOGE("could not write %s", shotPath_.c_str());
  shotPath_.clear();
}

// FOCUSED: input and playback. VISIBLE (a system menu over the app): keep
// playing, no input, and the app fades out (FocusFade). Anything lower (headset off, asleep, stopping):
// pause and save the position.
void XrFrontend::applyLifecycle() {
  if (!app_) return;
  Lifecycle l = forceFocus_ || state_ == XR_SESSION_STATE_FOCUSED ? Lifecycle::Focused
                : state_ == XR_SESSION_STATE_VISIBLE ? Lifecycle::Visible
                                                     : Lifecycle::Hidden;
  app_->setLifecycle(l);
}

// Asks for a refresh rate that suits what is on screen, once a second.
void XrFrontend::updateRefreshRate(double now) {
  if (!requestRate_ || rates_.empty() || ratesWrong_ || now < nextRateCheck_) return;
  nextRateCheck_ = now + 1.0;
  double fps = 0;
  if (app_->playing()) fps = app_->video().stats().containerFps;
  float want = chooseRefreshRate(rates_, fps);
  if (want > 0 && want != requested_ && want != rate_) {
    requested_ = want;
    XrResult r = requestRate_(session_, want);
    LOGI("asked for %.0f Hz (video %.3f fps): %d", want, fps, int(r));
  }
}

InputFrame XrFrontend::readInput(XrTime time, float dt) {
  InputFrame in;
  in.time = double(time) * 1e-9;
  in.dt = dt;
  // The head with its flags; the app's stabiliser decides what to trust.
  XrSpaceLocation hl{XR_TYPE_SPACE_LOCATION};
  if (XR_SUCCEEDED(xrLocateSpace(view_, local_, time, &hl))) {
    in.head = toPose(hl.pose);
    in.headOrientationValid = hl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    in.headPositionValid = hl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT;
    in.headOrientationTracked = hl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    in.headPositionTracked = hl.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    // VIEW space should sit between the eyes, but runtimes differ: the app
    // gets the point midway between the two views, so the screen faces
    // the eyes.
    XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
    vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    vli.displayTime = time;
    vli.space = view_;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t vc = 0;
    if (XR_SUCCEEDED(xrLocateViews(session_, &vli, &vs, 2, &vc, views)) && vc == 2 &&
        (vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT)) {
      Vec3 l = toPose(views[0].pose).position, r = toPose(views[1].pose).position;
      if (!eyesLogged_ || length(l - eyeL_) > 0.001f || length(r - eyeR_) > 0.001f) {
        Vec3 m = (l + r) * 0.5f;
        LOGI("xr: eyes at L(%.4f %.4f %.4f) R(%.4f %.4f %.4f) from VIEW space; midpoint offset (%.4f %.4f %.4f)", l.x,
             l.y, l.z, r.x, r.y, r.z, m.x, m.y, m.z);
        eyeL_ = l;
        eyeR_ = r;
        eyesLogged_ = true;
      }
      in.head = eyeCenter(in.head, l, r);
    }
  } else {
    in.headOrientationValid = in.headPositionValid = false;
    in.headOrientationTracked = in.headPositionTracked = false;
  }
  lastNow_ = in.time;
  {
    // Simulated faults (scripts) on top of what the runtime says.
    TrackingSim::Out o = trackingSim_.apply(in.head, in.time);
    in.head = o.reported.pose;
    in.headOrientationValid &= o.reported.orientationValid;
    in.headPositionValid &= o.reported.positionValid;
    in.headOrientationTracked &= o.reported.orientationTracked;
    in.headPositionTracked &= o.reported.positionTracked;
  }

  XrActiveActionSet active{actionSet_, XR_NULL_PATH};
  XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
  sync.countActiveActionSets = 1;
  sync.activeActionSets = &active;
  if (XR_FAILED(xrSyncActions(session_, &sync))) return in;

  auto getFloat = [&](XrAction a, XrPath sub) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = sub;
    XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT};
    xrGetActionStateFloat(session_, &gi, &s);
    return s.isActive ? s.currentState : 0.f;
  };
  auto getBool = [&](XrAction a, XrPath sub = XR_NULL_PATH) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = sub;
    XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
    xrGetActionStateBoolean(session_, &gi, &s);
    return s.isActive && s.currentState;
  };
  auto getVec = [&](XrAction a, XrPath sub) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = sub;
    XrActionStateVector2f s{XR_TYPE_ACTION_STATE_VECTOR2F};
    xrGetActionStateVector2f(session_, &gi, &s);
    return s.isActive ? Vec2{s.currentState.x, s.currentState.y} : Vec2{};
  };

  Vec2 sticks[2];
  // A script's simulated right controller: held low and to the right, 2.2 m
  // in front of the screen, aimed at a point on it (0..1 across and down).
  auto simulate = [&](PointerState& p) {
    // While a button is down the aim keeps the screen as it was at the
    // press, so dragging the screen does not drag the controller along.
    if (!simSelect_ && !simGrab_) {
      simScreen_ = app_->scriptScreenPose();
      simSize_ = app_->scriptScreenSize();
    }
    const Pose& sp = simScreen_;
    Vec3 target = sp.transform({(simAim_.x - 0.5f) * simSize_.x, (0.5f - simAim_.y) * simSize_.y, 0});
    // Placed from the screen, not the head: an idle headset's pose wanders.
    Vec3 origin = sp.transform({0.18f, -0.32f, 2.2f});
    p.source = PointerSource::Controller;
    p.active = true;
    p.ray = {origin, normalize(target - origin)};
    if (jitter_ > 0) p.ray.dir = shake(p.ray.dir, jitter_, noise_);
    p.right = sp.orientation.rotate({1, 0, 0});
    p.select = simSelect_;
    p.grab = simGrab_;
    p.stick = simStick_;
    in.userActive = true;
  };
  for (int h = 0; h < 2; ++h) {
    PointerState p;
    p.id = h;
    XrInteractionProfileState prof{XR_TYPE_INTERACTION_PROFILE_STATE};
    xrGetCurrentInteractionProfile(session_, hands_[h], &prof);
    char path[XR_MAX_PATH_LENGTH] = {};
    uint32_t len = 0;
    if (prof.interactionProfile != XR_NULL_PATH)
      xrPathToString(instance_, prof.interactionProfile, sizeof path, &len, path);
    p.source = std::strstr(path, "hand_interaction") ? PointerSource::Hand : PointerSource::Controller;

    XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
    bool tracked = XR_SUCCEEDED(xrLocateSpace(aimSpace_[h], local_, time, &loc)) &&
                   (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
                   (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
    p.active = tracked;
    if (tracked) {
      Pose pose = toPose(loc.pose);
      p.ray = {pose.position, pose.forward()};
      p.right = pose.right();
    }
    // Hysteresis on analog select and grab.
    float sel = getFloat(select_, hands_[h]);
    float grb = getFloat(grab_, hands_[h]);
    bool& sw = buttonWas_[h * 2], &gw = buttonWas_[h * 2 + 1];
    sw = sw ? sel > 0.35f : sel > 0.7f;
    gw = gw ? grb > 0.35f : grb > 0.75f;
    p.select = sw;
    p.grab = gw;
    sticks[h] = getVec(stick_, hands_[h]);
    p.stick = sticks[h];
    if (simPointer_ && h == kRight) {
      simulate(p);
      sticks[h] = p.stick;
    }
    if (tracked && (sw || gw || std::fabs(p.stick.x) > 0.1f || std::fabs(p.stick.y) > 0.1f)) in.userActive = true;
    in.pointers.push_back(p);
  }
  // Navigation stick: the one pushed further, unless that hand is busy
  // pushing the screen while grabbing.
  Vec2 nav;
  for (int h = 0; h < 2; ++h) {
    if (in.pointers[h].grab || in.pointers[h].select) continue;
    if (std::fabs(sticks[h].x) + std::fabs(sticks[h].y) > std::fabs(nav.x) + std::fabs(nav.y)) {
      nav = sticks[h];
      in.navStickPointer = h;
    }
  }
  in.navStick = nav;

  struct Btn { XrAction a; NavKey k; int slot; };
  Btn btns[] = {{accept_, NavKey::Accept, 4}, {back_, NavKey::Back, 5}, {tilt_, NavKey::RayTilt, 6}};
  for (auto& b : btns) {
    bool down = getBool(b.a);
    if (down && !buttonWas_[b.slot]) in.keys.push_back(b.k);
    buttonWas_[b.slot] = down;
  }
  double now = in.time;
  for (int h = 0; h < 2; ++h) {
    TapHold::Event e = stickTap_[h].update(getBool(stickClick_, hands_[h]), now);
    if (e == TapHold::Event::Tap) in.keys.push_back(NavKey::PlayPause);
    if (e == TapHold::Event::Hold) in.keys.push_back(NavKey::Recenter);
  }
  // Menu: the controls, on the press.
  bool menuDown = getBool(menu_);
  if (menuDown && !menuWas_) in.keys.push_back(NavKey::Menu);
  menuWas_ = menuDown;
  for (NavKey k : scriptKeys_) in.keys.push_back(k);
  scriptKeys_.clear();
  return in;
}

// SteamVR on the Steam Frame reports 120 Hz through XR_FB_display_refresh_rate
// and then runs the app at 72 Hz without a change event. The frame period
// is what the display really does; mpv is told that.
void XrFrontend::followDisplayPeriod(XrDuration period) {
  if (period <= 0) return;
  double hz = 1e9 / double(period);
  if (std::fabs(hz - rate_) < 0.5) {
    periodMismatch_ = 0;
    return;
  }
  if (++periodMismatch_ < 30) return;
  periodMismatch_ = 0;
  LOGI("display runs at %.2f Hz (runtime said %.1f)", hz, rate_);
  rate_ = float(hz);
  ratesWrong_ = true;
  app_->setDisplayRate(hz);
}

bool XrFrontend::frame() {
  XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO};
  XrFrameState fs{XR_TYPE_FRAME_STATE};
  double tWait = uptimeMs();
  XR_CHECK(xrWaitFrame(session_, &wi, &fs));
  double tBegin = uptimeMs();
  XR_CHECK(xrBeginFrame(session_, nullptr));
  followDisplayPeriod(fs.predictedDisplayPeriod);
  bool render = fs.shouldRender || renderAlways_;
  {
    // A picture drawn now reaches the display with the next frame's
    // submission when content images go out a frame late. A video all
    // around is drawn into the projection layer and goes out with this one.
    bool late = kReleaseNextFrame && !app_->scene().sphere;
    XrTime shown = fs.predictedDisplayTime + (late ? fs.predictedDisplayPeriod : 0);
    int64_t ns = int64_t(shown);
    timespec ts;
    if (toTimespec_ && XR_SUCCEEDED(toTimespec_(instance_, shown, &ts))) ns = int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
    if (frames_ == 100) {
      timespec now;
      clock_gettime(CLOCK_MONOTONIC, &now);
      LOGI("a picture drawn now reaches the display in %.1f ms",
           double(ns - (int64_t(now.tv_sec) * 1000000000 + now.tv_nsec)) * 1e-6);
    }
    app_->setDisplayTiming(ns, fs.predictedDisplayPeriod);
  }

  float dt = lastTime_ ? float(double(fs.predictedDisplayTime - lastTime_) * 1e-9) : 0.f;
  lastTime_ = fs.predictedDisplayTime;
  double now = double(fs.predictedDisplayTime) * 1e-9;
  script_.step(now, *this);
  InputFrame in = readInput(fs.predictedDisplayTime, dt);
  app_->update(in);
  // What was drawn last frame goes to the compositor now (see
  // kReleaseNextFrame); this frame's drawing goes out with the next.
  for (SwapchainSurface* s : liveSurfaces_) s->settle();
  app_->renderSurfaces();
  updateRefreshRate(now);

  std::vector<XrCompositionLayerBaseHeader*> layers;
  XrCompositionLayerProjection proj{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  XrCompositionLayerProjectionView pv[2];
  std::vector<XrCompositionLayerQuad> quads, overlayQuads;
  std::vector<XrCompositionLayerCylinderKHR> cyls;
  const SceneFrame& scene = app_->scene();
  // Ticks from the app (turning the screen), on the hand that asked.
  for (const HapticPulse& h : scene.haptics) {
    if (h.pointer < 0 || h.pointer > 1 || !haptic_) continue;
    XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};
    v.duration = XrDuration(h.seconds * 1e9);
    v.frequency = XR_FREQUENCY_UNSPECIFIED;
    v.amplitude = h.amplitude;
    XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = haptic_;
    hi.subactionPath = hands_[h.pointer];
    xrApplyHapticFeedback(session_, &hi, reinterpret_cast<const XrHapticBaseHeader*>(&v));
  }
  // Twice: 3D video takes a layer for each eye. `layers` points into these.
  quads.reserve(scene.layers.size() * 2);
  cyls.reserve(scene.layers.size() * 2);

  // The projection layer holds the environment or a 180/360 video, and
  // meshes the compositor cannot show. In the void with nothing like that
  // it is left out, and an unchanged quad layer is submitted again without
  // drawing.
  bool anyInProjection = false;
  for (const Layer& l : scene.layers) anyInProjection |= l.inProjection;
  // Without input focus everything fades out (FocusFade). The compositor
  // cannot fade a layer here (no XR_KHR_composition_layer_color_scale_bias
  // on SteamVR), so during the fade the app draws every layer, as last
  // shown, into the projection layer and fades that alone. Faded out, no
  // layer goes out at all and the runtime's own view shows: the real world
  // where ALPHA_BLEND is offered, else black.
  const bool gone = scene.shown <= 0.001f;
  const bool fading = !gone && scene.shown < 0.999f;
  bool projection = fading || (!gone && (!scene.environmentEmpty() || anyInProjection));
  bool passthrough = hasAlphaBlend_ && (scene.passthrough > 0.001f || fading || gone);

  bool videoSubmitted = false;
  auto* videoSc = dynamic_cast<SwapchainSurface*>(app_->videoSurface());
  if (render && !gone) {
    XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
    vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    vli.displayTime = fs.predictedDisplayTime;
    vli.space = local_;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t vc = 0;
    XR_CHECK(xrLocateViews(session_, &vli, &vs, 2, &vc, views));
    for (int e = 0; e < 2; ++e) {
      Pose eye = toPose(views[e].pose);
      Mat4 view = Mat4::view(eye);
      Mat4 pm = Mat4::projection(views[e].fov.angleLeft, views[e].fov.angleRight, views[e].fov.angleUp,
                                 views[e].fov.angleDown, 0.05f, 200.0f);
      if (projection) {
        if (const RenderTarget* t = eye_[e].acquire()) {
          t->bind();
          gl::enableSrgbWrite(true);
          renderer_.setDrawShown(fading);
          renderer_.drawView(scene, view, pm, eye.position, fading, e);
          renderer_.setDrawShown(false);
          if (fading) renderer_.fade(scene.shown);
          gl::enableSrgbWrite(false);
          eye_[e].release();
        }
      }
      pv[e] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
      pv[e].pose = views[e].pose;
      pv[e].fov = views[e].fov;
      pv[e].subImage.swapchain = eye_[e].handle;
      pv[e].subImage.imageRect = {{0, 0}, {eye_[e].width, eye_[e].height}};
    }
    if (projection) {
      proj.space = local_;
      proj.viewCount = 2;
      proj.views = pv;
      // With ALPHA_BLEND, the environment's alpha lets the room show through.
      if (passthrough || fading) proj.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
      layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&proj));
    }

    for (const Layer& l : scene.layers) {
      if (l.inProjection || fading) continue;
      auto* ss = dynamic_cast<SwapchainSurface*>(l.surface);
      if (!ss || !ss->swapchain().released) continue;
      if (ss == videoSc) videoSubmitted = true;
      XrCompositionLayerFlags flags = l.blend ? XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT : 0;
      // 3D video: the same layer twice, each for one eye and its part of the
      // image. Image rectangles count from the bottom here, as glViewport.
      const bool stereo = l.layout.stereo();
      for (int e = 0; e < (stereo ? 2 : 1); ++e) {
        PixelRect r = eyePixels(l.layout, e, ss->width, ss->height);
        XrSwapchainSubImage sub{ss->swapchain().handle, {{r.x, r.y}, {r.w, r.h}}, 0};
        XrEyeVisibility eyes = !stereo  ? XR_EYE_VISIBILITY_BOTH
                               : e == 0 ? XR_EYE_VISIBILITY_LEFT
                                        : XR_EYE_VISIBILITY_RIGHT;
        if (l.shape == Layer::Shape::Cylinder && hasCylinder_) {
          XrCompositionLayerCylinderKHR c{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
          c.layerFlags = flags;
          c.space = local_;
          c.eyeVisibility = eyes;
          c.subImage = sub;
          c.pose = toXr(l.pose);
          c.radius = l.radius;
          c.centralAngle = l.width / l.radius;
          c.aspectRatio = l.width / l.height;
          cyls.push_back(c);
          layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&cyls.back()));
        } else {
          XrCompositionLayerQuad q{XR_TYPE_COMPOSITION_LAYER_QUAD};
          q.layerFlags = flags;
          q.space = local_;
          q.eyeVisibility = eyes;
          q.subImage = sub;
          q.pose = toXr(l.pose);
          q.size = {l.width, l.height};
          quads.push_back(q);
          layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&quads.back()));
        }
      }
    }
    if (!shotPath_.empty()) captureFlat(views[0]);

    // Rays, cursors and handles on top of everything, while the runtime's
    // layer limit allows (rays and cursors come first, handles last).
    Vec3 mid = (toPose(views[0].pose).position + toPose(views[1].pose).position) * 0.5f;
    std::vector<OverlayCard> cards = overlayCards(scene.overlay, mid);
    size_t room = maxLayers_ > layers.size() ? maxLayers_ - layers.size() : 0;
    if (cards.size() > room) cards.resize(room);
    if (overlayOff_ || fading) cards.clear();
    overlayQuads.reserve(cards.size());
    if (!cards.empty()) {
      if (const RenderTarget* t = overlayAtlas_.acquire()) {
        t->bind();
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        gl::enableSrgbWrite(true);
        int x = 0, y = 0, shelf = 0;
        const int pad = 4;
        for (const OverlayCard& c : cards) {
          if (c.half.x < 1e-5f || c.half.y < 1e-5f) continue;
          if (x + c.cellW + pad > kAtlas) {
            x = 0;
            y += shelf + pad;
            shelf = 0;
          }
          if (y + c.cellH > kAtlas) continue;  // no room: leave this one out, smaller ones may fit
          glViewport(x, y, c.cellW, c.cellH);
          std::vector<OverlayShape> shapes;
          for (const OverlayShape* sh : c.shapes) shapes.push_back(*sh);
          Mat4 vp = Mat4::ortho(-c.half.x, c.half.x, -c.half.y, c.half.y) * Mat4::view(c.pose);
          renderer_.drawOverlay(shapes, vp, mid);
          XrCompositionLayerQuad q{XR_TYPE_COMPOSITION_LAYER_QUAD};
          q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
          q.space = local_;
          q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
          q.subImage = {overlayAtlas_.handle, {{x, y}, {c.cellW, c.cellH}}, 0};
          q.pose = toXr(c.pose);
          q.size = {c.half.x * 2, c.half.y * 2};
          overlayQuads.push_back(q);
          x += c.cellW + pad;
          shelf = std::max(shelf, c.cellH);
        }
        gl::enableSrgbWrite(false);
        overlayAtlas_.release();
        for (auto& q : overlayQuads) layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&q));
      }
    }
  }

  if ((!render || gone) && !shotPath_.empty()) {
    // The headset is idle: still take the scripted picture.
    XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
    vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    vli.displayTime = fs.predictedDisplayTime;
    vli.space = local_;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t vc = 0;
    if (XR_SUCCEEDED(xrLocateViews(session_, &vli, &vs, 2, &vc, views))) captureFlat(views[0]);
  }

  XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
  ei.displayTime = fs.predictedDisplayTime;
  ei.environmentBlendMode = passthrough ? XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND : opaqueMode_;
  ei.layerCount = uint32_t(layers.size());
  ei.layers = layers.data();
  XrResult er = xrEndFrame(session_, &ei);
  if (XR_FAILED(er) && !overlayQuads.empty() && !overlayOff_) {
    // Never let the pointer layers take the app down: drop them and go on.
    LOGE("xrEndFrame failed with %zu pointer layers: %d; pointer layers off", overlayQuads.size(), int(er));
    overlayOff_ = true;
    return true;
  }
  if (XR_FAILED(er)) {
    LOGE("xrEndFrame failed: %d", int(er));
    return false;
  }
  if (frames_++ == 0) LOGI("first frame submitted: %u layers", ei.layerCount);
  if (frameLogOn()) {
    // One line per frame for tools/framecheck.py: display time and period,
    // shouldRender, time in xrWaitFrame and from xrBeginFrame to the end of
    // xrEndFrame; what was drawn into the video swapchain (image, draw
    // number, mpv position; App's "D" lines carry the picture's frame code
    // and checksum), acquires and releases of it this
    // frame, the image the compositor now holds, whether the video layer
    // went out, the GPU wait before its release, the layer count and mpv's
    // dropped frames.
    if (!firstTime_) firstTime_ = fs.predictedDisplayTime;
    const App::VideoDraw& vd = app_->videoDraw();
    uint64_t acq = 0, rel = 0;
    int shown = -1;
    double gw = 0;
    if (videoSc) {
      const Swapchain& sc = videoSc->swapchain();
      acq = sc.acquires - logAcq_;
      rel = sc.releases - logRel_;
      logAcq_ = sc.acquires;
      logRel_ = sc.releases;
      shown = sc.released ? int(sc.shown) : -1;
      gw = rel ? sc.waitMs : 0;
    }
    frameLog("F %llu t=%.3f dp=%.3f sr=%d w=%.2f cpu=%.2f vd=%d img=%d ds=%llu pos=%.3f late=%.2f acq=%llu rel=%llu "
             "shown=%d sub=%d gw=%.2f L=%u drop=%lld",
             (unsigned long long)frames_, double(fs.predictedDisplayTime - firstTime_) * 1e-6,
             double(fs.predictedDisplayPeriod) * 1e-6, fs.shouldRender ? 1 : 0, tBegin - tWait,
             uptimeMs() - tBegin, vd.drawn ? 1 : 0, vd.image, (unsigned long long)vd.seq, vd.position, vd.late,
             (unsigned long long)acq, (unsigned long long)rel, shown, videoSubmitted ? 1 : 0, gw, ei.layerCount,
             (long long)app_->video().stats().frameDrops);
  }
  app_->presented();
  return true;
}

void XrFrontend::teardown() {
  if (app_) {
    app_->shutdown();
    app_.reset();
  }
  if (session_) {
    for (int e = 0; e < 2; ++e) {
      eye_[e].destroy();
      eye_[e] = {};
    }
    overlayAtlas_.destroy();
    overlayAtlas_ = {};
    for (auto& sp : aimSpace_)
      if (sp) xrDestroySpace(sp), sp = XR_NULL_HANDLE;
    if (local_) xrDestroySpace(local_);
    if (view_) xrDestroySpace(view_);
    local_ = view_ = XR_NULL_HANDLE;
    xrDestroySession(session_);
    session_ = XR_NULL_HANDLE;
  }
  if (actionSet_) xrDestroyActionSet(actionSet_);
  actionSet_ = XR_NULL_HANDLE;
  shotScene_.destroy();
  shotOut_.destroy();
  if (gfx_) gfx_->shutdown();
  if (instance_) xrDestroyInstance(instance_);
  instance_ = XR_NULL_HANDLE;
  running_ = false;
  state_ = XR_SESSION_STATE_UNKNOWN;
  lastTime_ = 0;
  requested_ = 0;
  ratesWrong_ = false;
  periodMismatch_ = 0;
}

bool XrFrontend::startAll(const ResumeState& resume) {
  if (!createInstance() || !createSession() || !createActions() || !createViewSwapchains()) return false;
  if (!renderer_.init()) return false;
  app_ = std::make_unique<App>();
  app_->hideUntilFocused();
  AppOptions o = opts_.app;
  o.resume = resume;
  if (resume.valid()) o.media.clear();
  if (!app_->init(o, this, gfx_->procLoader(), [] {})) return false;
  if (rate_ > 0) app_->setDisplayRate(rate_);
  if (renderAlways_) LOGI("drawing every frame, whatever the runtime says (MANATEE_XR_RENDER)");
  return true;
}

int XrFrontend::run() {
  if (!opts_.script.empty()) script_.parse(opts_.script);
  if (!startAll({})) return 1;

  while (!quit_ && !app_->quitRequested() && !quitSignalled()) {
    pollEvents();
    if (sessionLost_) {
      // XR_SESSION_STATE_LOSS_PENDING (or the instance going away): save
      // what was playing, tear everything down, and try again every second
      // until the runtime is back.
      sessionLost_ = false;
      ResumeState r = app_->suspend();
      LOGW("session lost; starting again");
      teardown();
      bool ok = false;
      while (!quit_ && !quitSignalled() && !(ok = startAll(r))) {
        teardown();
        std::this_thread::sleep_for(std::chrono::seconds(1));
      }
      if (!ok) break;
      continue;
    }
    if (!running_) {
      // Idle, focus lost or not started yet: do not spin.
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    if (!frame()) break;
  }
  if (running_ && session_) {
    xrRequestExitSession(session_);
    // Let the runtime walk the session through STOPPING.
    for (int i = 0; i < 100 && running_; ++i) {
      pollEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  teardown();
  return 0;
}

}  // namespace

int runXr(const FrontendOptions& opts) {
  XrFrontend fe(opts);
  return fe.run();
}

}  // namespace mt
