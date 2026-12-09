// Background downloads: the queue keeps going after the app closes.
//
// `manatee --download-service` runs the same download queue with no
// window, GPU, OpenXR or mpv: it opens the app's settings, store and
// volumes, signs in with the saved session, downloads (Jellyfin and
// yt-dlp, by the same rules) and syncs progress, then exits when nothing
// is left to do. It logs to downloads.log next to the app's log.
//
// One process owns the queue at a time. Both hold an flock on
// <data>/downloads.lock for as long as they run; the holder writes its
// process id into the file. When the app starts and the service holds the
// lock, the app sends it SIGTERM; the service stops its transfers (part
// files stay and resume later), releases the lock and exits, and the app
// takes over. The kernel drops an flock when its process dies, so a crash
// leaves no stale lock; the id in the file is only trusted while the lock
// is held, and only signalled when that process is a download service.
//
// When the app ends with downloads queued and the setting on, it starts
// the service: through systemd (a user unit it writes) when it runs with
// the default folders, else as a detached process of its own.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/config.h"
#include "media/model.h"

namespace mt::media::background {

// Settings file keys.
constexpr const char* kEnabledKey = "downloads.background";  // default on
constexpr const char* kChargerKey = "downloads.charger";     // default off
// Unix seconds when the app last handed the queue to the service. The next
// app run reads it for the Downloads tab and sets it to 0.
constexpr const char* kSinceKey = "downloads.background_since";

struct Settings {
  bool enabled = true;   // keep downloading after the app closes
  bool charger = false;  // keep the headset awake on the charger until done
};
Settings loadSettings(const Config& c);
void saveSettings(Config& c, const Settings& s);

// The folders a run uses, from --config-dir and --cache-dir (either may be
// empty), as the app picks them.
struct Dirs {
  std::string config, cache, data, logs;
};
Dirs dirsFor(const std::string& configDir, const std::string& cacheDir);

// The local store folder the app opens: the session's library, else the
// last library used, else "local". `devSession` as given to --dev-session.
std::string storeDir(const Dirs& d, const std::string& devSession);

// Queued or downloading rows (paused and failed ones wait for the user).
int pendingCount(const std::vector<DownloadEntry>& entries);
// The same, read from the store in `storeDir` (0 if there is none).
int pendingInStore(const std::string& storeDir);

// Plugged in: a Mains or USB supply online, or a battery Charging or Full.
// `dir` is /sys/class/power_supply, or a fake one in tests.
bool onCharger(const std::string& dir = "/sys/class/power_supply");

// The process with this id is a download service (its command line has
// --download-service).
bool isServiceProcess(int pid);

class QueueLock {
 public:
  explicit QueueLock(std::string path);
  ~QueueLock();
  QueueLock(const QueueLock&) = delete;
  QueueLock& operator=(const QueueLock&) = delete;

  // Takes the lock if free and writes this process id into the file.
  bool tryLock();
  bool held() const { return fd_ >= 0; }
  void release();
  // The id written by the holder, 0 if none.
  int holderPid() const;

  enum class Take { Taken, OtherApp, Failed };
  // For the app: takes the lock, stopping a download service that holds
  // it (SIGTERM, then SIGKILL after `termMs`). Another app holding it is
  // left alone (OtherApp). `isService` is replaceable for tests.
  Take takeOver(int termMs = 8000, int killMs = 2000,
                std::function<bool(int)> isService = isServiceProcess);
  // For the service: waits up to `ms` for the lock (the app may still be
  // closing). `stop` is checked between tries.
  bool waitFor(int ms, const std::function<bool()>& stop = nullptr);

  const std::string& path() const { return path_; }

 private:
  std::string path_;
  int fd_ = -1;
};

// Holds a systemd-logind sleep inhibitor (systemd-inhibit --what=sleep)
// while held. The helper reads a pipe this process keeps open, so it ends
// and releases the inhibitor if this process dies.
class SleepInhibitor {
 public:
  ~SleepInhibitor() { release(); }
  bool hold(const std::string& why);
  void release();
  bool held() const { return pid_ > 0; }
  // The command run (tests replace it).
  std::vector<std::string> command = {"systemd-inhibit", "--what=sleep", "--who=Manatee", "--mode=block"};

 private:
  int pid_ = -1;
  int pipe_ = -1;
};

// The systemd user unit that runs `execStart --download-service`.
std::string unitText(const std::string& execStart);
constexpr const char* kUnitName = "manatee-downloads.service";

struct LaunchOptions {
  std::string configDir, cacheDir, devSession;  // as the app got them
};
// Starts the service after the app: systemd with the default folders (the
// unit is written or updated first), else a detached process.
bool startService(const LaunchOptions& o);

// After the app ends (it holds the lock no more): with the setting on and
// downloads queued, notes the time for the Downloads tab and starts the
// service. True if it started one.
bool handOver(const LaunchOptions& o);

// Before the folders move from the app's old name (core/paths.h): stops
// and removes the old unit, matinee-downloads.service, if this app wrote
// it, and stops an old download service that holds the old queue lock.
// Returns false while an old app holds that lock: its folders must stay
// where they are this time. Adds lines for the log to `notes`.
// `unitDir` and `oldData` default to the real folders (tests pass others).
bool retireOldName(std::vector<std::string>& notes, std::string unitDir = {}, std::string oldData = {});

// The service itself. Returns the exit code.
int runService(const LaunchOptions& o);

}  // namespace mt::media::background
