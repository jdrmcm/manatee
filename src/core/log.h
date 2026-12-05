#pragma once

namespace mt {

enum class LogLevel { Debug, Info, Warn, Error };

void setLogLevel(LogLevel level);
// Milliseconds since the process started.
double uptimeMs();
void logf(LogLevel level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

}  // namespace mt

#define LOGD(...) ::mt::logf(::mt::LogLevel::Debug, __VA_ARGS__)
#define LOGI(...) ::mt::logf(::mt::LogLevel::Info, __VA_ARGS__)
#define LOGW(...) ::mt::logf(::mt::LogLevel::Warn, __VA_ARGS__)
#define LOGE(...) ::mt::logf(::mt::LogLevel::Error, __VA_ARGS__)
