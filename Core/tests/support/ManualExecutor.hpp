#pragma once

// A TaskExecutor whose jobs run only when a test says so, on the test thread,
// in any order. Background results then reach the engine as events exactly
// as they would from a worker thread, without sleeping or races.

#include <deque>
#include <functional>
#include <mutex>
#include <utility>

#include "runtime/TaskRunner.hpp"

namespace pointloom::test {

class ManualExecutor final : public TaskExecutor {
 public:
  bool submit(std::function<void()> job) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopped_) return false;
    jobs_.push_back(std::move(job));
    return true;
  }

  void shutdown() noexcept override {
    std::deque<std::function<void()>> dropped;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopped_ = true;
      dropped.swap(jobs_);
    }
  }

  size_t pending() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return jobs_.size();
  }

  /// Runs the oldest queued job. Returns false if there was none.
  bool runNext() { return run(true); }
  /// Runs the newest queued job (out of order).
  bool runLast() { return run(false); }

  /// Runs jobs (including ones they queue) until none is left.
  size_t runAll() {
    size_t count = 0;
    while (runNext()) ++count;
    return count;
  }

 private:
  bool run(bool oldest) {
    std::function<void()> job;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (jobs_.empty()) return false;
      if (oldest) {
        job = std::move(jobs_.front());
        jobs_.pop_front();
      } else {
        job = std::move(jobs_.back());
        jobs_.pop_back();
      }
    }
    job();
    return true;
  }

  mutable std::mutex mutex_;
  std::deque<std::function<void()>> jobs_;
  bool stopped_ = false;
};

}  // namespace pointloom::test
