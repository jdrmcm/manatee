// The Files page's stills (video/still_maker.h): made one at a time on a
// worker thread of low priority, kept on disk as JPEGs under the app's cache
// folder, oldest removed first when there are too many. Used like the
// texture cache: the page asks every frame for the one it shows, and a job
// nobody asks for any more stops.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

#include "core/tasks.h"
#include "video/still_maker.h"

namespace mt {

struct StillInfo {
  bool ok = false;    // `file` holds a picture
  std::string key;    // names the still in the texture cache
  std::string file;   // absolute path of the JPEG
  // Of the video; 0 where not known. Can be set with no picture.
  double duration = 0;
  int videoWidth = 0, videoHeight = 0;
};

class StillCache {
 public:
  using Maker = std::function<bool(const std::string& path, const std::string& layout, const std::atomic<bool>& cancel,
                                   VideoStill& out, std::string& error)>;
  struct Options {
    std::string dir;  // absolute; created by the worker
    int64_t maxBytes = 64ll << 20;  // about a thousand stills
    // How long a video is asked for before its still is made. One on disk
    // does not wait.
    int dwellMs = 200;
    Maker make = makeStill;
  };

  StillCache(Options o, MainQueue* main);
  // Stops the job. Waits a moment for the worker, no longer: a read from a
  // card that went away can hang, and the worker is then left behind.
  ~StillCache();
  StillCache(const StillCache&) = delete;
  StillCache& operator=(const StillCache&) = delete;

  // What is known about the still of a file, or null while it is being made
  // (or may not be made now). Never touches the disk. Asking starts or
  // keeps the job for this file and stops the one for another. Size and
  // modified time are part of the key, so a changed file gets a new still;
  // `layout` is the layout picked for it in the player.
  const StillInfo* get(const std::string& path, int64_t size, int64_t modified, const std::string& layout = {});
  // Once per frame, after the page asked: stops the job when nobody did, or
  // when stills are not `allowed` (a video plays or is about to).
  void endFrame(bool allowed);
  bool busy() const { return !pending_.empty(); }

  static std::string keyFor(const std::string& path, int64_t size, int64_t modified, const std::string& layout);
  // Where the still of `key` is kept.
  static std::string fileFor(const std::string& dir, const std::string& key);

 private:
  struct Shared;
  static void run(std::shared_ptr<Shared> s);
  void cancel();

  struct Known {
    StillInfo info;
    std::chrono::steady_clock::time_point made;
  };
  Options opts_;
  std::shared_ptr<Shared> shared_;  // with the worker, which may outlive this
  bool started_ = false;
  std::unordered_map<std::string, Known> known_;
  std::string pending_, lastAsked_;
  bool asked_ = false, allowed_ = true;
  AliveToken alive_ = makeAlive();
};

// A JPEG of `s` with the video's duration and size in a comment, and back
// from the file's first bytes. Empty or false on failure.
std::string encodeStill(const VideoStill& s);
bool readStillHeader(const std::string& file, StillInfo& out);

}  // namespace mt
