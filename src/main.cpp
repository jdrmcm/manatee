#include <signal.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "core/config.h"
#include "core/log.h"
#include "core/paths.h"
#include "media/background.h"
#include "platform/frontend.h"
#include "ui/style.h"

namespace {

std::atomic<bool> g_quitSignal{false};

void onQuitSignal(int) { g_quitSignal = true; }

void usage() {
  std::puts(
      "usage: matinee [options] [file or URL]\n"
      "\n"
      "With no file, opens the library (sign-in on first run).\n"
      "\n"
      "  --desktop          window with a virtual head (default)\n"
      "  --xr               OpenXR\n"
      "  --headless         offscreen rendering, no window (for scripts)\n"
      "  --script TEXT      scripted input, commands separated by ';'\n"
      "  --script-file PATH scripted input from a file\n"
      "  --size WxH         window or offscreen size (default 1600x900)\n"
      "  --mute             no audio output (ao=null)\n"
      "  --hwdec MODE       mpv hwdec mode (default: v4l2m2m-copy,auto-safe with a\n"
      "                     V4L2 decoder, else auto-safe)\n"
      "  --gles             use a GLES 3 context on the desktop\n"
      "  --start SECONDS    start position\n"
      "  --config-dir PATH  settings folder (default $XDG_CONFIG_HOME/matinee)\n"
      "  --cache-dir PATH   artwork and metadata cache (default <config-dir>/cache\n"
      "                     with --config-dir, else $XDG_CACHE_HOME/matinee)\n"
      "  --dev-session [P]  sign in with a development session file\n"
      "                     (default $XDG_CONFIG_HOME/matinee/dev-session.json)\n"
      "  --offline          no network at all: downloads only\n"
      "  --download-service download what is queued with no window, then exit\n"
      "                     (started by the app when it closes)\n"
      "  --no-passthrough   desktop: act as a headset without passthrough\n"
      "  --mpv K=V,K=V      extra mpv options\n"
      "  --verbose          debug logging\n"
      "\n"
      "Environment: MATINEE_HEADLESS=1, MATINEE_SCRIPT=..., MATINEE_MUTE=1,\n"
      "MATINEE_DEV_SESSION=1 or a path, MATINEE_FRAMELOG=1 (a line per XR frame),\n"
      "MATINEE_STYLE=tide, current, glass, ocean or floating (the look of the UI)\n"
      "\n"
      "The log goes to $XDG_STATE_HOME/matinee/matinee.log (<config-dir>/logs\n"
      "with --config-dir).");
}

bool envFlag(const char* name) {
  const char* v = std::getenv(name);
  return v && *v && std::strcmp(v, "0") != 0;
}

}  // namespace

namespace mt {
bool quitSignalled() { return g_quitSignal; }
}  // namespace mt

int main(int argc, char** argv) {
  mt::FrontendOptions o;
  enum { Desktop, Xr } mode = Desktop;
  bool service = false;
  o.headless = envFlag("MATINEE_HEADLESS");
  o.app.video.mute = envFlag("MATINEE_MUTE");
  if (const char* s = std::getenv("MATINEE_SCRIPT")) o.script = s;
  auto defaultDevSession = [] { return mt::configDir() + "/dev-session.json"; };
  if (const char* s = std::getenv("MATINEE_DEV_SESSION"); s && *s && std::strcmp(s, "0") != 0)
    o.app.devSession = std::strcmp(s, "1") == 0 ? defaultDevSession() : std::string(s);

  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&]() -> std::string {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "missing value for %s\n", a.c_str());
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "-h" || a == "--help") {
      usage();
      return 0;
    } else if (a == "--desktop") {
      mode = Desktop;
    } else if (a == "--xr") {
      mode = Xr;
    } else if (a == "--headless") {
      o.headless = true;
    } else if (a == "--script") {
      o.script = next();
    } else if (a == "--script-file") {
      std::ifstream f(next());
      std::stringstream ss;
      ss << f.rdbuf();
      o.script = ss.str();
    } else if (a == "--size") {
      std::string v = next();
      if (std::sscanf(v.c_str(), "%dx%d", &o.width, &o.height) != 2) {
        std::fprintf(stderr, "bad --size\n");
        return 2;
      }
    } else if (a == "--mute") {
      o.app.video.mute = true;
    } else if (a == "--hwdec") {
      o.app.video.hwdec = next();
    } else if (a == "--gles") {
      o.gles = true;
    } else if (a == "--start") {
      o.app.start = std::atof(next().c_str());
    } else if (a == "--config-dir") {
      o.app.configDir = next();
    } else if (a == "--cache-dir") {
      o.app.cacheDir = next();
    } else if (a == "--dev-session") {
      // Optional path argument.
      if (i + 1 < argc && argv[i + 1][0] != '-' && std::strstr(argv[i + 1], ".json"))
        o.app.devSession = argv[++i];
      else
        o.app.devSession = defaultDevSession();
    } else if (a == "--offline") {
      o.app.offline = true;
    } else if (a == "--download-service") {
      service = true;
    } else if (a == "--no-passthrough") {
      o.noPassthrough = true;
    } else if (a == "--mpv") {
      o.app.video.extra = next();
    } else if (a == "--verbose") {
      mt::setLogLevel(mt::LogLevel::Debug);
    } else if (!a.empty() && a[0] == '-') {
      std::fprintf(stderr, "unknown option %s\n", a.c_str());
      usage();
      return 2;
    } else {
      o.app.media = a;
    }
  }
  {
    mt::ui::StyleId st = mt::ui::StyleId::Tide;
    if (const char* s = std::getenv("MATINEE_STYLE"); s && *s && !mt::ui::parseStyle(s, st))
      std::fprintf(stderr, "unknown MATINEE_STYLE %s (tide, current, glass, ocean, floating)\n", s);
    mt::ui::setStyle(st);
  }
  namespace bg = mt::media::background;
  bg::LaunchOptions launch{o.app.configDir, o.app.cacheDir, o.app.devSession};
  if (service) return bg::runService(launch);
  {
    // The log file, and the frame log when MATINEE_FRAMELOG or
    // debug.framelog in the settings file asks for it.
    std::string dir = o.app.configDir.empty() ? mt::stateDir() : o.app.configDir + "/logs";
    mt::openLogFile(dir);
    mt::Config c;
    c.load((o.app.configDir.empty() ? mt::configDir() : o.app.configDir) + "/settings.conf");
    if (envFlag("MATINEE_FRAMELOG") || c.getBool("debug.framelog", false)) {
      mt::openFrameLog(dir);
      LOGI("frame log on: %s/frames.log", dir.c_str());
    }
  }
  // The download queue belongs to this run; a background service that
  // holds it stops first (media/background.h).
  bg::QueueLock lock(bg::dirsFor(o.app.configDir, o.app.cacheDir).data + "/downloads.lock");
  bool owner = lock.takeOver() == bg::QueueLock::Take::Taken;
  // SIGTERM, SIGINT or SIGHUP ends the run the same way as quitting.
  struct sigaction sa {};
  sa.sa_handler = onQuitSignal;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGTERM, &sa, nullptr);
  sigaction(SIGINT, &sa, nullptr);
  sigaction(SIGHUP, &sa, nullptr);

  int rc = 1;
  if (mode == Xr) {
#if MATINEE_HAS_XR
    rc = mt::runXr(o);
#else
    std::fprintf(stderr, "built without OpenXR\n");
#endif
  } else {
#if MATINEE_HAS_DESKTOP
    rc = mt::runDesktop(o);
#else
    std::fprintf(stderr, "built without the desktop front end\n");
#endif
  }
  if (owner) {
    lock.release();
    if (!o.app.offline) bg::handOver(launch);
  }
  return rc;
}
