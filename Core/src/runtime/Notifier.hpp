#pragma once

// Holds the App's event callback. Invocation happens under a mutex so that
// clearing the callback is a hard barrier: once set(nullptr) returns, the old
// callback is not running and never runs again. This is what lets the App
// free the callback context safely (SPEC 7.1 lifecycle).

#include <atomic>
#include <mutex>

#include "pointloom/Facade.hpp"

namespace pointloom {

class Notifier {
 public:
  void set(EventCallback callback, void* context) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = callback;
    context_ = context;
  }

  /// Signals PendingWork, coalescing repeated signals until the main thread
  /// calls beginProcessing().
  void signalPendingWork() noexcept {
    if (pendingSignalled_.exchange(true, std::memory_order_acq_rel)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (callback_ != nullptr) {
      callback_(context_, EventKind::PendingWork);
    } else {
      // Nobody was told; do not swallow the next signal (e.g. right after a
      // callback is installed).
      pendingSignalled_.store(false, std::memory_order_release);
    }
  }

  /// Called at the start of processPendingEvents(): later pushes signal again.
  void beginProcessing() noexcept { pendingSignalled_.store(false, std::memory_order_release); }

  void signal(EventKind kind) noexcept { invoke(kind); }

 private:
  void invoke(EventKind kind) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (callback_ != nullptr) callback_(context_, kind);
  }

  std::mutex mutex_;
  EventCallback callback_ = nullptr;
  void* context_ = nullptr;
  std::atomic<bool> pendingSignalled_{false};
};

}  // namespace pointloom
