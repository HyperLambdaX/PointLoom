#pragma once

// A small fixed-size worker pool built on std::thread (SPEC 4: no GCD, no
// std::jthread). Jobs must poll their own atomic cancel flag; the pool itself
// only guarantees that shutdown() returns after every worker has exited.

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace pointloom {

/// Where background jobs run. The engine uses thread pools; tests substitute
/// an executor that runs jobs by hand, in any order (no sleeping, no races).
class TaskExecutor {
 public:
  virtual ~TaskExecutor() = default;
  /// Queues a job. Returns false if the executor is shutting down.
  virtual bool submit(std::function<void()> job) = 0;
  /// Drops queued jobs that have not started and waits for running ones.
  virtual void shutdown() noexcept = 0;
};

class TaskRunner final : public TaskExecutor {
 public:
  explicit TaskRunner(uint32_t threadCount);
  ~TaskRunner() override;
  TaskRunner(const TaskRunner&) = delete;
  TaskRunner& operator=(const TaskRunner&) = delete;

  /// Queues a job. Returns false if the runner is shutting down.
  bool submit(std::function<void()> job) override;

  /// Drops queued jobs that have not started, waits for running jobs to return
  /// and joins all threads. Callers cancel running jobs (via their flags)
  /// before calling this. Dropped jobs are destroyed without running, so jobs
  /// must release their resources in their destructors or through results.
  void shutdown() noexcept override;

  /// Number of jobs queued or running (for tests).
  size_t pendingCount() const;

  /// True once shutdown() has started (for tests).
  bool stopping() const;

 private:
  void workerLoop();

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> jobs_;
  std::vector<std::thread> threads_;
  size_t running_ = 0;
  bool stopping_ = false;
};

}  // namespace pointloom
