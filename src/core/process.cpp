#include "core/process.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>

extern char** environ;

namespace mt {

namespace {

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
  std::vector<std::string> envStore;
  for (char** e = environ; e && *e; ++e) envStore.emplace_back(*e);
  for (auto& e : opts.env) {
    std::string name = e.substr(0, e.find('=') + 1);
    for (auto it = envStore.begin(); it != envStore.end();)
      it = it->rfind(name, 0) == 0 ? envStore.erase(it) : it + 1;
    envStore.push_back(e);
  }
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

}  // namespace mt
