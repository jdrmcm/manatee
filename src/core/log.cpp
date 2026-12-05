#include "core/log.h"

#include <time.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mt {

namespace {

// Process start in CLOCK_BOOTTIME seconds, from /proc (10 ms steps), so
// launch times include loading the program.
double processStart() {
  FILE* f = std::fopen("/proc/self/stat", "r");
  if (!f) return -1;
  char buf[1024];
  size_t n = std::fread(buf, 1, sizeof buf - 1, f);
  std::fclose(f);
  buf[n] = 0;
  const char* p = std::strrchr(buf, ')');
  if (!p) return -1;
  // Field 22 (starttime); fields after the command name start at 3.
  unsigned long long start = 0;
  int field = 2;
  for (const char* c = p + 1; *c; ++c) {
    if (*c == ' ') {
      ++field;
      if (field == 22) {
        start = std::strtoull(c + 1, nullptr, 10);
        break;
      }
    }
  }
  return double(start) / double(sysconf(_SC_CLK_TCK));
}

double bootNow() {
  timespec ts;
  clock_gettime(CLOCK_BOOTTIME, &ts);
  return double(ts.tv_sec) + ts.tv_nsec * 1e-9;
}

const double g_start = [] {
  double s = processStart();
  return s > 0 ? s : bootNow();
}();

}  // namespace

double uptimeMs() { return (bootNow() - g_start) * 1000.0; }

static LogLevel g_level = LogLevel::Info;

void setLogLevel(LogLevel level) { g_level = level; }

void logf(LogLevel level, const char* fmt, ...) {
  if (level < g_level) return;
  static const char* tags[] = {"debug", "info", "warn", "error"};
  std::fprintf(stderr, "[matinee %s] ", tags[int(level)]);
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(stderr, fmt, ap);
  va_end(ap);
  std::fputc('\n', stderr);
}

}  // namespace mt
