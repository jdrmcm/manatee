#include "core/process.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <thread>

extern char** environ;

namespace mt {

namespace {

std::vector<std::string> mergedEnv(const std::vector<std::string>& extra) {
  std::vector<std::string> envStore;
  for (char** e = environ; e && *e; ++e) envStore.emplace_back(*e);
  for (auto& e : extra) {
    std::string name = e.substr(0, e.find('=') + 1);
    for (auto it = envStore.begin(); it != envStore.end();)
      it = it->rfind(name, 0) == 0 ? envStore.erase(it) : it + 1;
    envStore.push_back(e);
  }
  return envStore;
}

int64_t nowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

ProcessResult runProcess(const std::vector<std::string>& args, const ProcessOptions& opts) {
  ProcessResult res;
  if (args.empty()) return res;
  int outPipe[2], errPipe[2];
  if (::pipe2(outPipe, O_CLOEXEC) != 0) return res;
  if (::pipe2(errPipe, O_CLOEXEC) != 0) {
    ::close(outPipe[0]);
    ::close(outPipe[1]);
    return res;
  }
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_adddup2(&fa, outPipe[1], 1);
  posix_spawn_file_actions_adddup2(&fa, errPipe[1], 2);
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setpgroup(&attr, 0);
  sigset_t none, all;
  sigemptyset(&none);
  sigfillset(&all);
  posix_spawnattr_setsigmask(&attr, &none);
  posix_spawnattr_setsigdefault(&attr, &all);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);

  std::vector<char*> argv;
  for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  std::vector<std::string> envStore = mergedEnv(opts.env);
  std::vector<char*> envp;
  for (auto& e : envStore) envp.push_back(const_cast<char*>(e.c_str()));
  envp.push_back(nullptr);

  pid_t pid = -1;
  int rc = posix_spawn(&pid, args[0].c_str(), &fa, &attr, argv.data(), envp.data());
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&attr);
  ::close(outPipe[1]);
  ::close(errPipe[1]);
  if (rc != 0) {
    ::close(outPipe[0]);
    ::close(errPipe[0]);
    res.err = std::strerror(rc);
    return res;
  }
  res.started = true;

  int64_t deadline = opts.timeoutMs > 0 ? nowMs() + opts.timeoutMs : 0;
  int64_t killAt = 0;  // after SIGTERM, SIGKILL if it is still there
  std::string line;
  bool outOpen = true, errOpen = true;
  char buf[16384];
  auto kill = [&] {
    if (killAt) return;
    ::kill(-pid, SIGTERM);
    killAt = nowMs() + 2000;
  };
  while (outOpen || errOpen) {
    if (opts.cancel && *opts.cancel && !res.cancelled) {
      res.cancelled = true;
      kill();
    }
    if (deadline && nowMs() > deadline && !res.timedOut) {
      res.timedOut = true;
      kill();
    }
    if (killAt && nowMs() > killAt) {
      ::kill(-pid, SIGKILL);
      break;
    }
    pollfd fds[2];
    int n = 0;
    if (outOpen) fds[n++] = {outPipe[0], POLLIN, 0};
    if (errOpen) fds[n++] = {errPipe[0], POLLIN, 0};
    int pr = ::poll(fds, nfds_t(n), 100);
    if (pr < 0 && errno != EINTR) break;
    for (int i = 0; i < n; ++i) {
      if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
      bool isOut = fds[i].fd == outPipe[0];
      ssize_t got = ::read(fds[i].fd, buf, sizeof buf);
      if (got <= 0) {
        if (got < 0 && errno == EINTR) continue;
        (isOut ? outOpen : errOpen) = false;
        continue;
      }
      if (isOut) {
        if (opts.keepOut && res.out.size() < opts.maxOutput) res.out.append(buf, size_t(got));
        if (opts.onLine) {
          for (ssize_t k = 0; k < got; ++k) {
            if (buf[k] == '\n' || buf[k] == '\r') {
              if (!line.empty()) opts.onLine(line);
              line.clear();
            } else if (line.size() < 65536) {
              line += buf[k];
            }
          }
        }
      } else if (res.err.size() < opts.maxOutput) {
        res.err.append(buf, size_t(got));
      }
    }
  }
  if (opts.onLine && !line.empty()) opts.onLine(line);
  ::close(outPipe[0]);
  ::close(errPipe[0]);
  int status = 0;
  while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (WIFEXITED(status)) res.exitCode = WEXITSTATUS(status);
  return res;
}

bool ChildProcess::start(const std::vector<std::string>& args, const std::vector<std::string>& env,
                         std::string* error) {
  stop(0);
  auto fail = [&](const char* what) {
    if (error) *error = std::string(what) + ": " + std::strerror(errno);
    return false;
  };
  if (args.empty()) return false;
  int master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
  if (master < 0) return fail("posix_openpt");
  char name[128];
  if (::grantpt(master) != 0 || ::unlockpt(master) != 0 || ::ptsname_r(master, name, sizeof name) != 0) {
    ::close(master);
    return fail("pty");
  }
  int slave = ::open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
  if (slave < 0) {
    ::close(master);
    return fail("pty");
  }
  // Raw: no echo, no CR added before each newline.
  termios t{};
  if (::tcgetattr(slave, &t) == 0) {
    ::cfmakeraw(&t);
    ::tcsetattr(slave, TCSANOW, &t);
  }
  int devnull = ::open("/dev/null", O_RDONLY | O_CLOEXEC);

  // Everything the child needs is made before fork: between fork and exec
  // only async-signal-safe calls are allowed.
  std::vector<char*> argv;
  for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  std::vector<std::string> envStore = mergedEnv(env);
  std::vector<char*> envp;
  for (auto& e : envStore) envp.push_back(const_cast<char*>(e.c_str()));
  envp.push_back(nullptr);
  pid_t parent = ::getpid();
  sigset_t none;
  sigemptyset(&none);

  pid_t pid = ::fork();
  if (pid < 0) {
    ::close(master);
    ::close(slave);
    if (devnull >= 0) ::close(devnull);
    return fail("fork");
  }
  if (pid == 0) {
    ::setsid();
    ::prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (::getppid() != parent) ::_exit(127);  // the app already went
    if (devnull >= 0) ::dup2(devnull, 0);
    ::dup2(slave, 1);
    ::dup2(slave, 2);
    struct sigaction dfl {};
    dfl.sa_handler = SIG_DFL;
    ::sigaction(SIGPIPE, &dfl, nullptr);
    ::sigprocmask(SIG_SETMASK, &none, nullptr);
    ::execve(argv[0], argv.data(), envp.data());
    ::_exit(127);
  }
  ::close(slave);
  if (devnull >= 0) ::close(devnull);
  ::fcntl(master, F_SETFL, ::fcntl(master, F_GETFL) | O_NONBLOCK);
  pid_ = pid;
  master_ = master;
  exitCode_ = -1;
  partial_.clear();
  return true;
}

bool ChildProcess::reap(bool wait) {
  if (pid_ <= 0) return true;
  int status = 0;
  pid_t r;
  do {
    r = ::waitpid(pid_, &status, wait ? 0 : WNOHANG);
  } while (r < 0 && errno == EINTR);
  if (r == 0) return false;
  exitCode_ = r > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  pid_ = -1;
  if (master_ >= 0) ::close(master_);
  master_ = -1;
  return true;
}

bool ChildProcess::read(const std::function<void(const std::string&)>& onLine) {
  if (pid_ <= 0) return false;
  char buf[8192];
  bool closed = false;
  for (;;) {
    ssize_t got = ::read(master_, buf, sizeof buf);
    if (got > 0) {
      for (ssize_t k = 0; k < got; ++k) {
        if (buf[k] == '\n' || buf[k] == '\r') {
          if (!partial_.empty() && onLine) onLine(partial_);
          partial_.clear();
        } else if (partial_.size() < 65536) {
          partial_ += buf[k];
        }
      }
      continue;
    }
    if (got < 0 && errno == EINTR) continue;
    // EIO once every copy of the terminal's other end is closed.
    closed = got == 0 || (got < 0 && errno != EAGAIN);
    break;
  }
  if (closed) {
    if (!partial_.empty() && onLine) onLine(partial_);
    partial_.clear();
    reap(true);
    return false;
  }
  return !reap(false);
}

int ChildProcess::stop(int graceMs) {
  if (pid_ <= 0) return exitCode_;
  ::kill(-pid_, SIGTERM);
  int64_t until = nowMs() + graceMs;
  while (!reap(false)) {
    if (nowMs() >= until) {
      ::kill(-pid_, SIGKILL);
      reap(true);
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return exitCode_;
}

std::string findOnPath(const std::string& name, const std::string& path) {
  size_t pos = 0;
  while (pos <= path.size()) {
    size_t colon = path.find(':', pos);
    std::string dir = path.substr(pos, colon == std::string::npos ? std::string::npos : colon - pos);
    if (!dir.empty()) {
      std::string f = dir + "/" + name;
      struct stat sb;
      if (::stat(f.c_str(), &sb) == 0 && S_ISREG(sb.st_mode) && ::access(f.c_str(), X_OK) == 0) return f;
    }
    if (colon == std::string::npos) break;
    pos = colon + 1;
  }
  return {};
}


}  // namespace mt
