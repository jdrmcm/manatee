#include "core/log.h"

#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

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

namespace {

std::mutex g_mu;
FILE* g_file = nullptr;
std::string g_dir;
long g_fileBytes = 0;
constexpr long kFileCap = 8L << 20;
FILE* g_frames = nullptr;
long g_frameBytes = 0;
constexpr long kFrameCap = 256L << 20;

// name.log becomes name.1.log, name.1.log becomes name.2.log, and so on;
// the oldest is dropped.
void rotate(const std::string& dir, const char* name, int keep) {
  auto path = [&](int i) { return dir + "/" + name + (i ? "." + std::to_string(i) : std::string()) + ".log"; };
  std::remove(path(keep).c_str());
  for (int i = keep - 1; i >= 0; --i) std::rename(path(i).c_str(), path(i + 1).c_str());
}

FILE* openIn(const std::string& dir, const char* name, int keep) {
  for (size_t i = 1; i <= dir.size(); ++i)
    if (i == dir.size() || dir[i] == '/') ::mkdir(dir.substr(0, i).c_str(), 0700);
  rotate(dir, name, keep);
  FILE* f = std::fopen((dir + "/" + name + ".log").c_str(), "w");
  if (f) std::setvbuf(f, nullptr, _IOLBF, 0);
  return f;
}

}  // namespace

void openLogFile(const std::string& dir, const char* name) {
  std::lock_guard<std::mutex> lock(g_mu);
  if (g_file) return;
  g_file = openIn(dir, name, 4);
  if (g_file) g_dir = dir;
}

std::string logDir() {
  std::lock_guard<std::mutex> lock(g_mu);
  return g_dir;
}

SideLog::~SideLog() {
  if (file_) std::fclose(file_);
}

bool SideLog::open(const std::string& dir, const char* name) {
  std::lock_guard<std::mutex> lock(mu_);
  if (file_) return true;
  file_ = openIn(dir, name, 4);
  return file_ != nullptr;
}

void SideLog::line(const std::string& text) {
  std::lock_guard<std::mutex> lock(mu_);
  if (!file_ || bytes_ >= kFileCap) return;
  int w = std::fprintf(file_, "%9.3f %s\n", uptimeMs() / 1000.0, text.c_str());
  if (w > 0) bytes_ += w;
  if (bytes_ >= kFileCap) std::fputs("log full\n", file_);
}

void openFrameLog(const std::string& dir) {
  std::lock_guard<std::mutex> lock(g_mu);
  if (g_frames) return;
  g_frames = openIn(dir, "frames", 1);
  if (g_frames) std::setvbuf(g_frames, nullptr, _IOFBF, 1 << 16);
}

bool frameLogOn() { return g_frames != nullptr; }

void frameLog(const char* fmt, ...) {
  if (!g_frames) return;
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  int n = std::vsnprintf(buf, sizeof buf - 1, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  n = std::min(n, int(sizeof buf - 2));
  buf[n++] = '\n';
  std::lock_guard<std::mutex> lock(g_mu);
  if (g_frameBytes > kFrameCap) return;
  g_frameBytes += n;
  std::fwrite(buf, 1, size_t(n), g_frames);
}

void logf(LogLevel level, const char* fmt, ...) {
  if (level < g_level) return;
  static const char* tags[] = {"debug", "info", "warn", "error"};
  char buf[2048];
  va_list ap;
  va_start(ap, fmt);
  int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  std::lock_guard<std::mutex> lock(g_mu);
  std::fprintf(stderr, "[matinee %s] %s\n", tags[int(level)], buf);
  if (g_file && g_fileBytes < kFileCap) {
    int w = std::fprintf(g_file, "%9.3f %-5s %s\n", uptimeMs() / 1000.0, tags[int(level)], buf);
    if (w > 0) g_fileBytes += w;
    if (g_fileBytes >= kFileCap) std::fputs("log full\n", g_file);
  }
}

}  // namespace mt
