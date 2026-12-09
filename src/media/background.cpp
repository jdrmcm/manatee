#include "media/background.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "core/log.h"
#include "core/paths.h"
#include "core/process.h"
#include "core/tasks.h"
#include "media/cache_store.h"
#include "media/library_repository.h"
#if MANATEE_YOUTUBE
#include "media/media_tools.h"
#endif
#include "media/offline_store.h"
#include "media/session.h"
#include "media/volumes.h"
#include "net/http.h"

extern char** environ;

namespace fs = std::filesystem;

namespace mt::media::background {

namespace {

int64_t steadyMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string readSmall(const std::string& path) {
  std::ifstream f(path);
  std::string s;
  std::getline(f, s);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
  return s;
}

std::string readAll(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

// Sleeps up to `ms`, or less when a signal is waiting on `sigFd`.
bool waitSignal(int sigFd, int ms) {
  if (sigFd < 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    return false;
  }
  pollfd p{sigFd, POLLIN, 0};
  return ::poll(&p, 1, ms) > 0 && (p.revents & POLLIN);
}

bool onPath(const std::string& name) {
  const char* path = std::getenv("PATH");
  return !findOnPath(name, path ? path : "/usr/bin:/bin").empty();
}

}  // namespace

// ---------------------------------------------------------------- settings

Settings loadSettings(const Config& c) {
  Settings s;
  s.enabled = c.getBool(kEnabledKey, true);
  s.charger = c.getBool(kChargerKey, false);
  return s;
}

void saveSettings(Config& c, const Settings& s) {
  c.setBool(kEnabledKey, s.enabled);
  c.setBool(kChargerKey, s.charger);
}

Dirs dirsFor(const std::string& configDir, const std::string& cacheDir) {
  Dirs d;
  d.config = configDir.empty() ? mt::configDir() : configDir;
  d.cache = !cacheDir.empty() ? cacheDir : !configDir.empty() ? configDir + "/cache" : mt::cacheDir();
  d.data = configDir.empty() ? mt::dataDir() : configDir + "/data";
  d.logs = configDir.empty() ? mt::stateDir() : configDir + "/logs";
  return d;
}

namespace {

Session loadAnySession(const Dirs& d, const std::string& devSession) {
  Session s;
  if (!devSession.empty()) loadDevSession(devSession, s);
  else loadSession(d.config + "/session.json", s);
  return s;
}

}  // namespace

std::string storeDir(const Dirs& d, const std::string& devSession) {
  Session s = loadAnySession(d, devSession);
  if (s.valid()) return d.cache + "/" + s.cacheKey();
  Config c;
  c.load(d.config + "/settings.conf");
  std::string key = c.getString("library.key");
  return d.cache + "/" + (key.empty() ? std::string("local") : key);
}

int pendingCount(const std::vector<DownloadEntry>& entries) {
  int n = 0;
  for (auto& e : entries) n += e.state == DownloadState::Queued || e.state == DownloadState::Downloading ? 1 : 0;
  return n;
}

int pendingInStore(const std::string& dir) {
  std::error_code ec;
  if (!fs::exists(dir + "/meta.db", ec)) return 0;
  CacheStore store;
  if (!store.open(dir + "/meta.db")) return 0;
  int n = 0;
  for (auto& r : offline_store::loadDownloads(store))
    n += r.state == DownloadState::Queued || r.state == DownloadState::Downloading ? 1 : 0;
  store.close();
  return n;
}

// ---------------------------------------------------------------- charger

bool onCharger(const std::string& dir) {
  std::error_code ec;
  for (auto& entry : fs::directory_iterator(dir, ec)) {
    std::string p = entry.path().string();
    std::string type = readSmall(p + "/type");
    // Controllers and other devices report their own batteries.
    if (readSmall(p + "/scope") == "Device") continue;
    if (type == "Mains" || type == "USB" || type == "Wireless") {
      if (readSmall(p + "/online") == "1") return true;
    } else if (type == "Battery") {
      std::string st = readSmall(p + "/status");
      if (st == "Charging" || st == "Full" || st == "Not charging") return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------- lock

bool isServiceProcess(int pid) {
  if (pid <= 0) return false;
  std::string cmd = readAll("/proc/" + std::to_string(pid) + "/cmdline");
  size_t at = 0;
  while (at < cmd.size()) {
    size_t end = cmd.find('\0', at);
    if (end == std::string::npos) end = cmd.size();
    if (cmd.compare(at, end - at, "--download-service") == 0) return true;
    at = end + 1;
  }
  return false;
}

QueueLock::QueueLock(std::string path) : path_(std::move(path)) {}

QueueLock::~QueueLock() { release(); }

bool QueueLock::tryLock() {
  if (fd_ >= 0) return true;
  ensureDir(fs::path(path_).parent_path().string());
  int fd = ::open(path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  if (fd < 0) return false;
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    ::close(fd);
    return false;
  }
  std::string pid = std::to_string(::getpid()) + "\n";
  if (::ftruncate(fd, 0) != 0 || ::pwrite(fd, pid.data(), pid.size(), 0) != ssize_t(pid.size()))
    LOGW("downloads: could not write the lock file");
  fd_ = fd;
  return true;
}

void QueueLock::release() {
  if (fd_ < 0) return;
  // Leave the file: removing it would let a waiter lock a file nobody else
  // opens any more.
  [[maybe_unused]] int r = ::ftruncate(fd_, 0);
  ::flock(fd_, LOCK_UN);
  ::close(fd_);
  fd_ = -1;
}

int QueueLock::holderPid() const { return std::atoi(readSmall(path_).c_str()); }

QueueLock::Take QueueLock::takeOver(int termMs, int killMs, std::function<bool(int)> isService) {
  if (tryLock()) return Take::Taken;
  // The holder writes its id just after locking: give it a moment.
  int pid = 0;
  for (int i = 0; i < 10 && (pid = holderPid()) <= 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (tryLock()) return Take::Taken;
  }
  if (pid <= 0 || !isService(pid)) {
    if (tryLock()) return Take::Taken;
    LOGW("downloads: another Manatee holds the queue; this one leaves it alone");
    return Take::OtherApp;
  }
  int64_t t0 = steadyMs();
  LOGI("downloads: asking the background service to stop");
  ::kill(pid, SIGTERM);
  auto waitLock = [&](int ms) {
    int64_t until = steadyMs() + ms;
    while (steadyMs() < until) {
      if (tryLock()) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return tryLock();
  };
  if (waitLock(termMs)) {
    LOGI("downloads: taken over from the background service in %lld ms", (long long)(steadyMs() - t0));
    return Take::Taken;
  }
  LOGW("downloads: the background service did not stop; killing it");
  if (isService(pid)) ::kill(pid, SIGKILL);
  if (waitLock(killMs)) return Take::Taken;
  LOGE("downloads: could not take the queue");
  return Take::Failed;
}

bool QueueLock::waitFor(int ms, const std::function<bool()>& stop) {
  int64_t until = steadyMs() + ms;
  while (true) {
    if (tryLock()) return true;
    if (steadyMs() >= until || (stop && stop())) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

// ---------------------------------------------------------------- sleep

bool SleepInhibitor::hold(const std::string& why) {
  if (pid_ > 0) return true;
  int p[2];
  if (::pipe2(p, O_CLOEXEC) != 0) return false;
  std::vector<std::string> args = command;
  args.push_back("--why=" + why);
  args.push_back("cat");
  std::vector<char*> argv;
  for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, p[0], 0);
  posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  sigset_t none, all;
  sigemptyset(&none);
  sigfillset(&all);
  posix_spawnattr_setsigmask(&attr, &none);
  posix_spawnattr_setsigdefault(&attr, &all);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
  pid_t pid = -1;
  int rc = posix_spawnp(&pid, argv[0], &fa, &attr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&attr);
  ::close(p[0]);
  if (rc != 0) {
    ::close(p[1]);
    LOGW("downloads: no sleep inhibitor (%s)", std::strerror(rc));
    return false;
  }
  // Refused (no permission, no logind): it ends at once.
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  int status = 0;
  if (::waitpid(pid, &status, WNOHANG) == pid) {
    ::close(p[1]);
    LOGW("downloads: the sleep inhibitor ended at once (status %d)", status);
    return false;
  }
  pid_ = pid;
  pipe_ = p[1];
  return true;
}

void SleepInhibitor::release() {
  if (pid_ <= 0) return;
  ::close(pipe_);  // the helper reads end of file and exits
  pipe_ = -1;
  int status = 0;
  int64_t until = steadyMs() + 2000;
  while (::waitpid(pid_, &status, WNOHANG) == 0) {
    if (steadyMs() > until) {
      ::kill(pid_, SIGKILL);
      ::waitpid(pid_, &status, 0);
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  pid_ = -1;
}

// ---------------------------------------------------------------- start

std::string unitText(const std::string& execStart) {
  return "# Written by Manatee: downloads that carry on after the app closes.\n"
         "[Unit]\n"
         "Description=Manatee background downloads\n"
         "\n"
         "[Service]\n"
         "Type=exec\n"
         "ExecStart=\"" + execStart + "\" --download-service\n"
         "Nice=10\n"
         "IOSchedulingClass=best-effort\n"
         "IOSchedulingPriority=7\n"
         "TimeoutStopSec=20\n";
}

namespace {

std::string ownExe() {
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  return ec ? std::string() : exe.string();
}

// The launcher script next to bin/ in a bundle (it sets LD_LIBRARY_PATH),
// else the program itself.
std::string launcher(const std::string& exe) {
  fs::path sh = fs::path(exe).parent_path().parent_path() / "manatee.sh";
  if (::access(sh.c_str(), X_OK) == 0) return sh.string();
  return exe;
}

std::string userUnitDir() {
  const char* xdg = std::getenv("XDG_CONFIG_HOME");
  const char* home = std::getenv("HOME");
  return xdg && *xdg ? std::string(xdg) + "/systemd/user" : std::string(home ? home : ".") + "/.config/systemd/user";
}

bool viaSystemd(const std::string& exe) {
  if (!onPath("systemctl") || !std::getenv("XDG_RUNTIME_DIR")) return false;
  std::string dir = userUnitDir();
  std::string path = dir + "/" + kUnitName;
  std::string text = unitText(launcher(exe));
  ProcessOptions po;
  po.timeoutMs = 10000;
  if (readAll(path) != text) {
    ensureDir(dir);
    std::ofstream f(path + ".tmp", std::ios::binary | std::ios::trunc);
    f << text;
    f.close();
    std::error_code ec;
    fs::rename(path + ".tmp", path, ec);
    if (!f || ec) {
      LOGW("downloads: could not write the systemd unit");
      return false;
    }
    LOGI("downloads: systemd unit written");
    runProcess({"/usr/bin/env", "systemctl", "--user", "daemon-reload"}, po);
  }
  ProcessResult r = runProcess({"/usr/bin/env", "systemctl", "--user", "start", "--no-block", kUnitName}, po);
  if (!r.ok()) {
    LOGW("downloads: systemctl could not start the service (%d)", r.exitCode);
    return false;
  }
  return true;
}

bool spawnDetached(const std::string& exe, const LaunchOptions& o) {
  std::vector<std::string> args = {exe, "--download-service"};
  if (!o.configDir.empty()) args.insert(args.end(), {"--config-dir", o.configDir});
  if (!o.cacheDir.empty()) args.insert(args.end(), {"--cache-dir", o.cacheDir});
  if (!o.devSession.empty()) args.insert(args.end(), {"--dev-session", o.devSession});
  std::vector<char*> argv;
  for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  sigset_t none, all;
  sigemptyset(&none);
  sigfillset(&all);
  posix_spawnattr_setsigmask(&attr, &none);
  posix_spawnattr_setsigdefault(&attr, &all);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
  pid_t pid = -1;
  int rc = posix_spawn(&pid, exe.c_str(), &fa, &attr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&attr);
  if (rc != 0) {
    LOGW("downloads: could not start the service (%s)", std::strerror(rc));
    return false;
  }
  LOGI("downloads: background service started (process %d)", int(pid));
  return true;
}

}  // namespace

bool retireOldName(std::vector<std::string>& notes, std::string unitDir, std::string oldData) {
  if (unitDir.empty()) unitDir = userUnitDir();
  if (oldData.empty()) oldData = mt::oldDataDir();
  const std::string oldUnit = "matinee-downloads.service";
  std::string unitPath = unitDir + "/" + oldUnit;
  if (readAll(unitPath).rfind("# Written by matinee", 0) == 0) {
    ProcessOptions po;
    po.timeoutMs = 25000;  // the old unit gives the service 20 s to stop
    bool systemd = onPath("systemctl") && std::getenv("XDG_RUNTIME_DIR");
    if (systemd) {
      runProcess({"/usr/bin/env", "systemctl", "--user", "stop", oldUnit}, po);
      runProcess({"/usr/bin/env", "systemctl", "--user", "disable", oldUnit}, po);
    }
    std::error_code ec;
    fs::remove(unitPath, ec);
    if (systemd) runProcess({"/usr/bin/env", "systemctl", "--user", "daemon-reload"}, po);
    notes.push_back(ec ? "could not remove " + unitPath : "removed the old unit " + unitPath);
  }
  std::error_code ec;
  std::string lockPath = oldData + "/downloads.lock";
  if (!fs::exists(lockPath, ec)) return true;
  QueueLock old(lockPath);
  QueueLock::Take t = old.takeOver();
  old.release();
  if (t == QueueLock::Take::OtherApp) {
    notes.push_back("the old app is running (it holds " + lockPath + ")");
    return false;
  }
  return true;
}

bool startService(const LaunchOptions& o) {
  std::string exe = ownExe();
  if (exe.empty()) return false;
  bool defaults = o.configDir.empty() && o.cacheDir.empty() && o.devSession.empty();
  if (defaults && viaSystemd(exe)) {
    LOGI("downloads: background service started through systemd");
    return true;
  }
  return spawnDetached(exe, o);
}

bool handOver(const LaunchOptions& o) {
  Dirs d = dirsFor(o.configDir, o.cacheDir);
  Config c;
  std::string path = d.config + "/settings.conf";
  c.load(path);
  if (!loadSettings(c).enabled) return false;
  int n = pendingInStore(storeDir(d, o.devSession));
  if (n == 0) return false;
  LOGI("downloads: %d left for the background service", n);
  c.set(kSinceKey, std::to_string(int64_t(std::time(nullptr))));
  c.save(path);
  return startService(o);
}

// ---------------------------------------------------------------- service

namespace {

constexpr int kLockWaitMs = 15000;     // the app may still be closing
constexpr int kRouteWaitMs = 30000;    // no network at the start
constexpr int kNoRouteMs = 60000;      // network gone while running
constexpr int kStuckMs = 180000;       // nothing downloading (server away, retries far apart)
constexpr int kTickMs = 5000;          // charger and network checks

}  // namespace

int runService(const LaunchOptions& o) {
  // Signals arrive through a file descriptor; block them before any thread
  // starts so every thread inherits the mask.
  sigset_t sigs;
  sigemptyset(&sigs);
  sigaddset(&sigs, SIGTERM);
  sigaddset(&sigs, SIGINT);
  sigaddset(&sigs, SIGHUP);
  pthread_sigmask(SIG_BLOCK, &sigs, nullptr);
  int sigFd = ::signalfd(-1, &sigs, SFD_CLOEXEC | SFD_NONBLOCK);

  Dirs d = dirsFor(o.configDir, o.cacheDir);
  openLogFile(d.logs, "downloads");
  LOGI("download service: start");
  Config cfg;
  cfg.load(d.config + "/settings.conf");
  Settings set = loadSettings(cfg);
  if (!set.enabled) {
    LOGI("download service: background downloads are off");
    return 0;
  }
  bool stopping = false;
  auto signalled = [&] {
    if (stopping) return true;
    signalfd_siginfo si;
    if (sigFd >= 0 && ::read(sigFd, &si, sizeof si) == ssize_t(sizeof si)) {
      LOGI("download service: signal %u, stopping", si.ssi_signo);
      stopping = true;
    }
    return stopping;
  };

  QueueLock lock(d.data + "/downloads.lock");
  if (!lock.waitFor(kLockWaitMs, signalled)) {
    LOGI("download service: the queue is in use; nothing to do");
    return 0;
  }
  std::string dir = storeDir(d, o.devSession);
  if (pendingInStore(dir) == 0) {
    LOGI("download service: nothing queued");
    return 0;
  }
  for (int64_t until = steadyMs() + kRouteWaitMs; !LibraryRepository::hasNetworkRoute();) {
    if (steadyMs() >= until) {
      LOGI("download service: no network; downloads wait for the app");
      return 0;
    }
    if (waitSignal(sigFd, 2000) && signalled()) return 0;
  }

  int64_t started = int64_t(std::time(nullptr));
  int wakeFd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  {
    MainQueue main;
    main.setWake([wakeFd] {
      uint64_t one = 1;
      [[maybe_unused]] ssize_t n = ::write(wakeFd, &one, sizeof one);
    });
    net::CurlTransport transport;
    CacheStore store;
    store.open(dir + "/meta.db");
    SystemVolumes volumeSource;
    VolumeList volumes(&volumeSource, d.data + "/downloads");
#if MANATEE_YOUTUBE
    MediaTools tools(d.data + "/tools", &transport, true);
    tools.refresh();
    tools.waitIdle(15000);
#endif

    LibraryRepository::Options ro;
    ro.session = loadAnySession(d, o.devSession);
    ro.networkAllowed = true;
#if MANATEE_YOUTUBE
    ro.tools = &tools;
#endif
    ro.artDir = dir + "/offline-art";
    ro.folderPrefix = fs::path(dir).filename().string();
    ro.volume = cfg.getString("downloads.volume", VolumeList::kInternal);
    ro.prefs.language = cfg.getString("subs.lang");
    ro.prefs.mode = cfg.getString("subs.mode");
    auto repo = std::make_unique<LibraryRepository>(ro, &store, &transport, &main, &volumes);
    repo->start();
    SleepInhibitor inhibitor;
    // MANATEE_POWER_SUPPLY stands in for /sys/class/power_supply (tests).
    const char* ps = std::getenv("MANATEE_POWER_SUPPLY");
    std::string powerDir = ps && *ps ? ps : "/sys/class/power_supply";

    int64_t lastMove = steadyMs(), noRouteSince = 0;
    int64_t lastBytes = -1;
    const char* why = "done";
    while (true) {
      pollfd fds[2] = {{sigFd, POLLIN, 0}, {wakeFd, POLLIN, 0}};
      ::poll(fds, 2, kTickMs);
      if (fds[1].revents & POLLIN) {
        uint64_t v;
        [[maybe_unused]] ssize_t n = ::read(wakeFd, &v, sizeof v);
      }
      main.drain();
      if (signalled()) {
        why = "asked to stop";
        break;
      }
      std::vector<DownloadEntry> entries = repo->downloadEntries();
      if (pendingCount(entries) == 0) break;
      int64_t now = steadyMs(), bytes = 0;
      bool running = false;
      for (auto& e : entries) {
        bytes += e.done;
        running |= e.state == DownloadState::Downloading;
      }
      if (running || bytes != lastBytes) lastMove = now;
      lastBytes = bytes;
      if (now - lastMove > kStuckMs) {
        why = "nothing moves";
        break;
      }
      if (LibraryRepository::hasNetworkRoute()) {
        noRouteSince = 0;
      } else {
        if (!noRouteSince) noRouteSince = now;
        if (now - noRouteSince > kNoRouteMs) {
          why = "network gone";
          break;
        }
      }
      bool wantAwake = set.charger && onCharger(powerDir);
      if (wantAwake && !inhibitor.held()) {
        if (inhibitor.hold("Finishing downloads on the charger")) LOGI("download service: on the charger, sleep held off");
      } else if (!wantAwake && inhibitor.held()) {
        inhibitor.release();
        LOGI("download service: off the charger, sleep allowed");
      }
    }
    int finished = 0, left = 0;
    for (auto& e : repo->downloadEntries()) {
      finished += e.state == DownloadState::Done && e.completed >= started ? 1 : 0;
      left += e.state == DownloadState::Queued || e.state == DownloadState::Downloading ? 1 : 0;
    }
    LOGI("download service: %s; %d finished, %d left", why, finished, left);
    // Progress made in the app goes to the server before the end.
    if (!stopping) {
      for (int64_t until = steadyMs() + 10000; repo->syncing() && steadyMs() < until;)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      repo->flush(2000);
    }
    inhibitor.release();
    repo.reset();  // stops transfers; part files stay for the next run
    main.drain();
    store.close();
  }
  ::close(wakeFd);
  lock.release();
  LOGI("download service: exit");
  return 0;
}

}  // namespace mt::media::background
