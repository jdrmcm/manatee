// Scripted input for automated runs. Commands are separated by ';' or new
// lines, for example:
//   wait-loaded; point 0.5 0.5; click; wait 1; shot /tmp/a.png; quit
// See docs/testing.md for the full list.
#pragma once

#include <string>
#include <vector>

#include "input/input.h"

namespace mt {

class App;

class ScriptHost {
 public:
  virtual ~ScriptHost() = default;
  virtual void scriptPoint(float nx, float ny) = 0;  // 0..1 across the view
  virtual void scriptButton(bool grab, bool down) = 0;
  virtual void scriptKey(NavKey k) = 0;
  virtual void scriptWheel(float notches) = 0;
  virtual void scriptStick(float x, float y) = 0;
  virtual void scriptHead(float yawDeg, float pitchDeg) = 0;
  virtual void scriptScreenshot(const std::string& path) = 0;
  virtual void scriptText(const std::string& utf8) = 0;  // '\b' erases
  // Starts or stops frame timing; stopping prints a PERF line.
  virtual void scriptPerf(bool start) = 0;
  virtual void scriptQuit() = 0;
  virtual App& scriptApp() = 0;
  // Simulated tracking faults (see input/tracking_sim.h); desktop only.
  virtual void scriptFault(const std::vector<std::string>& args) {}
  // Session state: focused, visible, hidden, or lost (the app is torn down
  // and made again, as after XR_SESSION_STATE_LOSS_PENDING).
  virtual void scriptSession(const std::string& state) {}
  // Peek button held or released.
  // The desktop pointer acts as a hand (pinch, no buttons) or the mouse.
  virtual void scriptPointerSource(PointerSource s) {}
  // The pointer's own thumbstick (moves focus; pushes while grabbing).
  virtual void scriptPointerStick(float x, float y) {}
  // Shakes the pointer ray by up to `degrees` each frame (a shaky hand).
  virtual void scriptJitter(float degrees) {}
  // Which eye's picture the desktop view shows (0 left, 1 right).
  virtual void scriptEye(int eye) {}
};

class ScriptRunner {
 public:
  bool parse(const std::string& text);
  // Runs every command that is due. Call each loop iteration.
  void step(double now, ScriptHost& host);
  bool active() const { return !cmds_.empty() && pc_ < cmds_.size(); }
  // Seconds until the runner wants to be called again (0 = now).
  double timeout(double now) const;

 private:
  struct Cmd {
    std::string op;
    std::vector<std::string> args;
  };
  std::vector<Cmd> cmds_;
  size_t pc_ = 0;
  double waitUntil_ = 0;
  bool waitingLoad_ = false;
  double idleSince_ = -1, idleDeadline_ = 0;
  bool waitingIdle_ = false;
  bool waitingDownloads_ = false;
  bool waitingTools_ = false;
  int waitingCast_ = -100;  // a cast state code to wait for
  double castDeadline_ = 0;
  std::string waitingJf_;  // a Jellyfin cast state to wait for
  double jfDeadline_ = 0;
  std::string waitingAirplay_;  // an AirPlay state to wait for
  double airplayDeadline_ = 0;
  double toolsDeadline_ = 0;
  double downloadsDeadline_ = 0;
  // Animated pointer move
  bool moving_ = false;
  double moveStart_ = 0, moveDur_ = 0;
  float from_[2] = {0.5f, 0.5f}, to_[2] = {0.5f, 0.5f}, cur_[2] = {0.5f, 0.5f};
  // Stats baseline
  long long dropMark_ = 0, decDropMark_ = 0, delayedMark_ = 0;
  double markTime_ = 0;
  double avsyncMax_ = 0;
  bool sampling_ = false;
};

}  // namespace mt
