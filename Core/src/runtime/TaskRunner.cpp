#include "runtime/TaskRunner.hpp"

#include <utility>

namespace pointloom {

TaskRunner::TaskRunner(uint32_t threadCount) {
  const uint32_t n = threadCount == 0 ? 1 : threadCount;
  threads_.reserve(n);
  try {
    for (uint32_t i = 0; i < n; ++i) threads_.emplace_back([this] { workerLoop(); });
  } catch (...) {
    shutdown();
    throw;
  }
}

TaskRunner::~TaskRunner() { shutdown(); }

bool TaskRunner::submit(std::function<void()> job) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return false;
    jobs_.push_back(std::move(job));
  }
  cv_.notify_one();
  return true;
}

void TaskRunner::shutdown() noexcept {
  std::deque<std::function<void()>> dropped;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    dropped.swap(jobs_);
  }
  cv_.notify_all();
  for (std::thread& t : threads_) {
    if (t.joinable()) t.join();
  }
  threads_.clear();
  dropped.clear();  // destroy un-started jobs outside the lock
}

size_t TaskRunner::pendingCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return jobs_.size() + running_;
}

bool TaskRunner::stopping() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return stopping_;
}

void TaskRunner::workerLoop() {
  for (;;) {
    std::function<void()> job;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
      if (stopping_) return;
      job = std::move(jobs_.front());
      jobs_.pop_front();
      ++running_;
    }
    try {
      job();
    } catch (...) {
      // Jobs report failures through their results; never let an exception
      // escape a worker thread (it would terminate the process).
    }
    job = nullptr;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      --running_;
    }
  }
}

}  // namespace pointloom
