// Background work. A TaskPool runs jobs on worker threads; a MainQueue
// carries results back to the main thread, which drains it once per frame.
// UI code stays single threaded: callbacks given to the repository and the
// image loader always run from MainQueue::drain.
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mt {

class TaskPool {
 public:
  TaskPool(int threads, const char* name);
  ~TaskPool();
  TaskPool(const TaskPool&) = delete;
  TaskPool& operator=(const TaskPool&) = delete;

  // `urgent` jobs run before queued ones (the image loader uses this so
  // what is on screen now loads before what scrolled past).
  void post(std::function<void()> job, bool urgent = false);
  // Drops jobs that have not started. Running jobs finish.
  void clear();
  size_t pending() const;
  // No queued or running jobs.
  bool idle() const;
  // Waits up to `ms` for the pool to go idle. True if it did.
  bool waitIdle(int ms);

 private:
  void run();
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> jobs_;
  std::vector<std::thread> threads_;
  int running_ = 0;
  std::condition_variable idleCv_;
  bool stop_ = false;
};

class MainQueue {
 public:
  // `wake` may be called from any thread to get the main loop running.
  void setWake(std::function<void()> wake);
  void post(std::function<void()> fn);
  // Runs everything queued so far. Returns the number of callbacks run.
  int drain();
  bool empty() const;

 private:
  mutable std::mutex mu_;
  std::vector<std::function<void()>> items_;
  std::function<void()> wake_;
};

// Shared flag that lets late callbacks see their owner went away.
using AliveToken = std::shared_ptr<bool>;
inline AliveToken makeAlive() { return std::make_shared<bool>(true); }

}  // namespace mt
