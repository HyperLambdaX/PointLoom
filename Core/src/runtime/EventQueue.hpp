#pragma once

// Thread-safe FIFO used by background threads and GPU completion handlers to
// hand results to the main thread (ADR-013). Producers only push; the main
// thread pops in bounded batches inside Engine::processPendingEvents().

#include <cstddef>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace pointloom {

template <class T>
class EventQueue {
 public:
  /// Returns true when the queue was empty before this push.
  bool push(T value) {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool wasEmpty = items_.empty();
    items_.push_back(std::move(value));
    return wasEmpty;
  }

  /// Removes up to `maxCount` items in FIFO order.
  std::vector<T> popBatch(size_t maxCount) {
    std::vector<T> out;
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t n = items_.size() < maxCount ? items_.size() : maxCount;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
      out.push_back(std::move(items_.front()));
      items_.pop_front();
    }
    return out;
  }

  std::vector<T> drainAll() { return popBatch(static_cast<size_t>(-1)); }

  bool empty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return items_.empty();
  }

  size_t size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return items_.size();
  }

 private:
  mutable std::mutex mutex_;
  std::deque<T> items_;
};

}  // namespace pointloom
