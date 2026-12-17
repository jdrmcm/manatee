#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/log.h"
#include "core/paths.h"
#include "media/background.h"
#include "platform/frontend.h"

namespace {

std::atomic<bool> g_quitSignal{false};

void onQuitSignal(int) { g_quitSignal = true; }

void usage() {
  std::puts(
      "usage: manatee [options] [file or URL]\n"
      "\n"
      "With no file, opens the library (sign-in on first run).\n"
      "\n"
      "  --desktop          window with a virtual head (default)\n"
      "  --xr               OpenXR\n"
      "  --overlay          SteamVR overlay over other VR apps (OpenVR)\n"
      "  --headless         offscreen rendering, no window (for scripts)\n"
      "  --script TEXT      scripted input, commands separated by ';'\n"
      "  --script-file PATH scripted input from a file\n"
      "  --size WxH         window or offscreen size (default 1600x900)\n"
      "  --mute             no audio output (ao=null)\n"
      "  --hwdec MODE       mpv hwdec mode (default: v4l2m2m-copy,auto-safe with a\n"
      "                     V4L2 decoder, else auto-safe)\n"
      "  --gles             use a GLES 3 context on the desktop\n"
      "  --start SECONDS    start position\n"
      "  --config-dir PATH  settings folder (default $XDG_CONFIG_HOME/manatee)\n"
      "  --cache-dir PATH   artwork and metadata cache (default <config-dir>/cache\n"
      "                     with --config-dir, else $XDG_CACHE_HOME/manatee)\n"
      "  --dev-session [P]  sign in with a development session file\n"
      "                     (default $XDG_CONFIG_HOME/manatee/dev-session.json)\n"
      "  --offline          no network at all: downloads only\n"
      "  --download-service download what is queued with no window, then exit\n"
      "                     (started by the app when it closes)\n"
      "  --migrate-only     move the folders of the app's old name (matinee) to\n"
      "                     the new one, then exit (every start does this)\n"
      "  --no-passthrough   desktop: act as a headset without passthrough\n"
      "  --mpv K=V,K=V      extra mpv options\n"
      "  --verbose          debug logging\n"
      "\n"
      "Environment: MANATEE_HEADLESS=1, MANATEE_SCRIPT=..., MANATEE_MUTE=1,\n"
      "MANATEE_DEV_SESSION=1 or a path, MANATEE_FRAMELOG=1 (a line per XR frame),\n"
      "MANATEE_MEDIA_KEYS=0 (no media keys or headphone buttons; 1 turns them on\n"
      "with --headless, where they are off)\n"
      "\n"
      "The log goes to $XDG_STATE_HOME/manatee/manatee.log (<config-dir>/logs\n"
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
  enum { Desktop, Xr, Overlay } mode = Desktop;
  bool service = false, migrateOnly = false;
  o.headless = envFlag("MANATEE_HEADLESS");
  o.app.video.mute = envFlag("MANATEE_MUTE");
  if (const char* s = std::getenv("MANATEE_SCRIPT")) o.script = s;
  auto defaultDevSession = [] { return mt::configDir() + "/dev-session.json"; };
  if (const char* s = std::getenv("MANATEE_DEV_SESSION"); s && *s && std::strcmp(s, "0") != 0)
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
    } else if (a == "--overlay") {
      mode = Overlay;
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
    } else if (a == "--migrate-only") {
      migrateOnly = true;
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
  // A scripted run must not take the buttons from a player in use.
  const char* keys = std::getenv("MANATEE_MEDIA_KEYS");
  o.app.mediaKeys = keys && *keys ? envFlag("MANATEE_MEDIA_KEYS") : !o.headless;
  namespace bg = mt::media::background;
  // The app was called matinee: with the default folders, its old unit
  // and download service stop first, then its folders move to the new
  // name (kept as they are while an old app still runs).
  std::vector<std::string> moved;
  if (o.app.configDir.empty() || migrateOnly) {
    bool move = bg::retireOldName(moved);
    for (auto& n : mt::migrateOldDirs(move)) moved.push_back(n);
  }
  if (migrateOnly) {
    for (auto& n : moved) std::printf("%s\n", n.c_str());
    std::printf("config %s\nstate %s\ncache %s\ndata %s\n", mt::configDir().c_str(), mt::stateDir().c_str(),
                mt::cacheDir().c_str(), mt::dataDir().c_str());
    return 0;
  }
  bg::LaunchOptions launch{o.app.configDir, o.app.cacheDir, o.app.devSession};
  if (service) {
    for (auto& n : moved) LOGI("%s", n.c_str());
    return bg::runService(launch);
  }
  // One copy at a time per settings folder: opening the launcher twice
  // would stack two screens. The second copy says so and leaves, before
  // it touches the log files or the download queue. (Runs with their own
  // --config-dir, as scripted tests use, do not get in the way.)
  std::string instancePath = (o.app.configDir.empty() ? mt::configDir() : o.app.configDir) + "/instance.lock";
  bg::QueueLock instance(instancePath);
  mt::ensureDir(o.app.configDir.empty() ? mt::configDir() : o.app.configDir);
  if (int fd = ::open(instancePath.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644); fd < 0) {
    LOGW("could not open %s (%s); not checking for another copy", instancePath.c_str(), std::strerror(errno));
  } else {
    ::close(fd);
    if (!instance.tryLock()) {
      LOGI("Manatee is already running (pid %d); this copy exits", instance.holderPid());
      return 3;
    }
  }
  {
    // The log file, and the frame log when MANATEE_FRAMELOG or
    // debug.framelog in the settings file asks for it.
    std::string dir = o.app.configDir.empty() ? mt::stateDir() : o.app.configDir + "/logs";
    mt::openLogFile(dir);
    for (auto& n : moved) LOGI("%s", n.c_str());
    mt::Config c;
    c.load((o.app.configDir.empty() ? mt::configDir() : o.app.configDir) + "/settings.conf");
    if (envFlag("MANATEE_FRAMELOG") || c.getBool("debug.framelog", false)) {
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
#if MANATEE_HAS_XR
    rc = mt::runXr(o);
#else
    std::fprintf(stderr, "built without OpenXR\n");
#endif
  } else if (mode == Overlay) {
#if MANATEE_HAS_OVERLAY
    rc = mt::runOverlay(o);
#else
    std::fprintf(stderr, "built without the overlay front end\n");
#endif
  } else {
#if MANATEE_HAS_DESKTOP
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
