#pragma once

#include <cstdio>
#include <mutex>
#include <string>

namespace mt {

enum class LogLevel { Debug, Info, Warn, Error };

void setLogLevel(LogLevel level);
// Milliseconds since the process started.
double uptimeMs();
void logf(LogLevel level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

// Copies the log (info and up, or everything with --verbose) to
// <dir>/<name>.log. The last four runs stay as <name>.1.log ..
// <name>.4.log; a file stops growing at 8 MB.
void openLogFile(const std::string& dir, const char* name = "matinee");
// The folder openLogFile wrote to; empty when there is no log file.
std::string logDir();

// A log of its own beside the main one, <dir>/<name>.log, kept and capped
// the same way: the last four runs stay, a file stops at 8 MB. For the
// output of a helper program. Lines may come from any thread.
class SideLog {
 public:
  SideLog() = default;
  SideLog(const SideLog&) = delete;
  SideLog& operator=(const SideLog&) = delete;
  ~SideLog();
  bool open(const std::string& dir, const char* name);
  bool isOpen() const { return file_ != nullptr; }
  void line(const std::string& text);

 private:
  std::mutex mu_;
  std::FILE* file_ = nullptr;
  long bytes_ = 0;
};

// The frame log: one line per XR frame in <dir>/frames.log (the previous
// run's in frames.1.log), up to 256 MB. Off unless opened.
void openFrameLog(const std::string& dir);
bool frameLogOn();
void frameLog(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

}  // namespace mt

#define LOGD(...) ::mt::logf(::mt::LogLevel::Debug, __VA_ARGS__)
#define LOGI(...) ::mt::logf(::mt::LogLevel::Info, __VA_ARGS__)
#define LOGW(...) ::mt::logf(::mt::LogLevel::Warn, __VA_ARGS__)
#define LOGE(...) ::mt::logf(::mt::LogLevel::Error, __VA_ARGS__)
