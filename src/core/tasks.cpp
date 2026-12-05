#include "core/tasks.h"

#include <pthread.h>

#include <chrono>

namespace mt {

TaskPool::TaskPool(int threads, const char* name) {
  for (int i = 0; i < threads; ++i) {
    threads_.emplace_back([this] { run(); });
    pthread_setname_np(threads_.back().native_handle(), name);
  }
}

TaskPool::~TaskPool() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    stop_ = true;
    jobs_.clear();
  }
  cv_.notify_all();
  for (auto& t : threads_) t.join();
}

void TaskPool::post(std::function<void()> job, bool urgent) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (urgent)
      jobs_.push_front(std::move(job));
    else
      jobs_.push_back(std::move(job));
  }
  cv_.notify_one();
}

void TaskPool::clear() {
  std::lock_guard<std::mutex> lock(mu_);
  jobs_.clear();
}

bool TaskPool::idle() const {
  std::lock_guard<std::mutex> lock(mu_);
  return jobs_.empty() && running_ == 0;
}

bool TaskPool::waitIdle(int ms) {
  std::unique_lock<std::mutex> lock(mu_);
  return idleCv_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return jobs_.empty() && running_ == 0; });
}

size_t TaskPool::pending() const {
  std::lock_guard<std::mutex> lock(mu_);
  return jobs_.size();
}

void TaskPool::run() {
  while (true) {
    std::function<void()> job;
    {
      std::unique_lock<std::mutex> lock(mu_);
      cv_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
      if (stop_) return;
      job = std::move(jobs_.front());
      jobs_.pop_front();
      ++running_;
    }
    job();
    {
      std::lock_guard<std::mutex> lock(mu_);
      --running_;
    }
    idleCv_.notify_all();
  }
}

void MainQueue::setWake(std::function<void()> wake) {
  std::lock_guard<std::mutex> lock(mu_);
  wake_ = std::move(wake);
}

void MainQueue::post(std::function<void()> fn) {
  std::function<void()> wake;
  {
    std::lock_guard<std::mutex> lock(mu_);
    items_.push_back(std::move(fn));
    wake = wake_;
  }
  if (wake) wake();
}

int MainQueue::drain() {
  std::vector<std::function<void()>> items;
  {
    std::lock_guard<std::mutex> lock(mu_);
    items.swap(items_);
  }
  for (auto& f : items) f();
  return int(items.size());
}

bool MainQueue::empty() const {
  std::lock_guard<std::mutex> lock(mu_);
  return items_.empty();
}

}  // namespace mt
