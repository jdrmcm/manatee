// Entry points for the front ends. Each drives the same App.
#pragma once

#include <string>

#include "app/app.h"

namespace mt {

struct FrontendOptions {
  AppOptions app;
  std::string script;   // scripted input, see app/script.h
  int width = 1600, height = 900;
  bool gles = false;    // desktop/headless: GLES 3 context instead of GL core
  bool headless = false;
  bool fixedStep = false;  // headless: advance time 1/60 s per frame, no sleeping
  bool noPassthrough = false;  // desktop: act as a runtime without passthrough
};

// SIGTERM, SIGINT or SIGHUP arrived: quit as if asked to.
bool quitSignalled();

int runDesktop(const FrontendOptions& opts);  // window, or offscreen when headless
int runXr(const FrontendOptions& opts);
int runOverlay(const FrontendOptions& opts);  // SteamVR overlay app (OpenVR)

}  // namespace mt
