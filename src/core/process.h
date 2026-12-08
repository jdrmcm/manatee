// Runs a program with an argument vector (no shell) and collects what it
// prints. Called from worker threads only.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mt {

struct ProcessOptions {
  // Kills the program after this long (0: no limit).
  int timeoutMs = 0;
  // Set from another thread to kill the program.
  std::shared_ptr<std::atomic<bool>> cancel;
  // Called for each line of standard output as it arrives. The line is
  // still kept in ProcessResult::out unless `keepOut` is false.
  std::function<void(const std::string&)> onLine;
  bool keepOut = true;
  // Extra environment, "NAME=value", on top of this process's own.
  std::vector<std::string> env;
  // Output beyond this many bytes is dropped (each stream).
  size_t maxOutput = 64u << 20;
};

struct ProcessResult {
  bool started = false;
  int exitCode = -1;   // -1 if it did not exit normally
  bool timedOut = false;
  bool cancelled = false;
  std::string out, err;
  bool ok() const { return started && exitCode == 0 && !timedOut && !cancelled; }
};

// argv[0] is the program's path. The program gets its own process group,
// so a kill also stops what it started (yt-dlp runs Deno).
ProcessResult runProcess(const std::vector<std::string>& argv, const ProcessOptions& opts = {});

// A program that runs alongside the app until stopped. Its standard output
// and error go through a pseudo-terminal, so it prints line by line as it
// would in a terminal (a pipe would hold its output in a buffer). It gets a
// process group of its own and SIGTERM when the thread that started it
// ends, so it never outlives the app. One thread starts, reads and stops it.
class ChildProcess {
 public:
  ChildProcess() = default;
  ChildProcess(const ChildProcess&) = delete;
  ChildProcess& operator=(const ChildProcess&) = delete;
  ~ChildProcess() { stop(0); }

  // argv[0] is the program's path; `env` adds "NAME=value" to this
  // process's own environment.
  bool start(const std::vector<std::string>& argv, const std::vector<std::string>& env, std::string* error);
  bool running() const { return pid_ > 0; }
  int pid() const { return pid_; }
  // Poll this for POLLIN; -1 when not running.
  int fd() const { return master_; }
  // Reads what is waiting and calls `onLine` for each whole line. Returns
  // false once the program has ended (then exitCode() tells how).
  bool read(const std::function<void(const std::string&)>& onLine);
  // SIGTERM to its group, SIGKILL after `graceMs`. Returns the exit code.
  int stop(int graceMs = 3000);
  // The exit status of the last run: its code, or -1 for a signal.
  int exitCode() const { return exitCode_; }

 private:
  bool reap(bool wait);
  int pid_ = -1;
  int master_ = -1;
  int exitCode_ = -1;
  std::string partial_;
};

// `name` in the colon separated `path` list if it is there and executable.
std::string findOnPath(const std::string& name, const std::string& path);

}  // namespace mt
