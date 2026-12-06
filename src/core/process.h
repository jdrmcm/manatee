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

}  // namespace mt
