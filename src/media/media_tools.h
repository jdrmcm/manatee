// yt-dlp and Deno: the programs that read YouTube and other sites. They are
// not built into the app. YouTube changes often and yt-dlp follows within
// days, so both live as plain files that the app can replace.
//
// Where they are found, first match wins:
//   <data>/tools/yt-dlp, <data>/tools/deno   put there by update()
//   yt-dlp and deno on PATH                  installed by hand
// update() fetches the latest release of each from GitHub (yt-dlp's
// standalone build for this CPU, Deno's zip), checks it against the
// release's SHA-256 sums, runs it once, and only then replaces the old one.
//
// yt-dlp needs a JavaScript runtime for YouTube's player challenges; Deno
// 2.3 or later is the one it prefers. Its standalone build carries the
// challenge scripts (yt-dlp-ejs), so nothing is fetched at run time.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/tasks.h"
#include "net/http.h"

namespace mt::media {

struct ToolInfo {
  std::string path;     // empty: not found
  std::string version;  // as the program reports it
  bool managed = false;  // in the app's tools folder (update() replaces it)
  bool found() const { return !path.empty(); }
};

struct ToolsStatus {
  ToolInfo ytdlp, deno;
  bool checking = false, updating = false;
  std::string message;  // progress of an update, or how the last one ended
  bool denoUsable = false;  // found and new enough for yt-dlp
};

class MediaTools {
 public:
  // `dir` holds the managed copies. `transport` must outlive this.
  MediaTools(std::string dir, net::Transport* transport, bool networkAllowed);
  ~MediaTools();
  MediaTools(const MediaTools&) = delete;
  MediaTools& operator=(const MediaTools&) = delete;

  // Finds both programs and asks their versions (worker thread).
  void refresh();
  // Fetches the latest yt-dlp and Deno into the tools folder (worker
  // thread). Does nothing with the network off.
  void update();
  ToolsStatus status() const;
  // Goes up whenever status() changes.
  uint64_t version() const { return version_; }
  // Any thread: status changed (wake the main loop).
  std::function<void()> onChange;
  bool networkAllowed() const { return network_; }
  // yt-dlp was found.
  bool ready() const;
  // The start of every yt-dlp command line: the program, no user config,
  // and where Deno is. Empty if yt-dlp is not there.
  std::vector<std::string> ytdlpCommand() const;
  // Blocks until no check or update runs (scripts, tests).
  bool waitIdle(int ms) { return pool_.waitIdle(ms); }
  const std::string& dir() const { return dir_; }
  // Off by default. On: a resolve that failed because the video needs an
  // account (age check, members only, private) tries once more with
  // Firefox's cookies (ytdlp::cookiesArgs). Never on the first try.
  void setCookiesFallback(bool on) { cookies_ = on; }
  bool cookiesFallback() const { return cookies_; }

 private:
  void find();
  void doUpdate();
  bool updateYtdlp(std::string& note);
  bool updateDeno(std::string& note);
  void setMessage(const std::string& m);
  void changed();

  std::string dir_;
  net::Transport* transport_;
  bool network_;
  mutable std::mutex mu_;
  ToolsStatus st_;
  std::atomic<uint64_t> version_{1};
  std::atomic<bool> cookies_{false};
  std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
  TaskPool pool_{1, "mt-tools"};  // last: its thread stops before the members it uses go
};

namespace tools {

// "x86_64" or "aarch64": the CPU this build runs on.
std::string arch();
// Release file names for a CPU.
std::string ytdlpAsset(const std::string& arch);
std::string denoAsset(const std::string& arch);
// Versions from `yt-dlp --version` ("2026.12.06") and `deno --version`
// ("2.9.8"). Empty when the output is not what they print.
std::string parseYtdlpVersion(const std::string& out);
std::string parseDenoVersion(const std::string& out);
// Dotted numbers compared field by field: "2.10.0" >= "2.3".
bool versionAtLeast(const std::string& have, const std::string& want);
// The hash for `file` in a sums file ("<hex>  <name>" lines, "*" allowed
// before the name), lower case, or empty.
std::string sumFor(const std::string& sums, const std::string& file);
// The first file in a zip archive named `name` (stored or deflated).
bool unzipFile(const std::string& zip, const std::string& name, std::string& out);
// `name` in the colon separated `path` list if it is there and executable.
std::string findOnPath(const std::string& name, const std::string& path);

// SHA-256, fed in pieces.
class Sha256 {
 public:
  Sha256();
  void add(const void* data, size_t n);
  std::string hex();  // finishes

 private:
  void block(const uint8_t* p);
  uint32_t h_[8];
  uint8_t buf_[64];
  size_t used_ = 0;
  uint64_t bits_ = 0;
};
std::string sha256(const std::string& data);

}  // namespace tools

}  // namespace mt::media
