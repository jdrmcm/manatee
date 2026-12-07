#pragma once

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
