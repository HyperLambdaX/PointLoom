#pragma once

// Injected time source (ADR-018). The core never reads the system clock
// directly and never creates platform timers.

#include <atomic>
#include <chrono>

namespace pointloom {

class Clock {
 public:
  virtual ~Clock() = default;
  /// Monotonic time in seconds. Only differences are meaningful.
  virtual double nowSeconds() const noexcept = 0;
};

class SteadyClock final : public Clock {
 public:
  double nowSeconds() const noexcept override {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
  }
};

/// A clock that only moves when told to. Used by tests (no sleeping).
class ManualClock final : public Clock {
 public:
  explicit ManualClock(double start = 1000.0) noexcept : now_(start) {}
  double nowSeconds() const noexcept override { return now_.load(std::memory_order_acquire); }
  void advance(double seconds) noexcept {
    now_.store(now_.load(std::memory_order_acquire) + seconds, std::memory_order_release);
  }
  void set(double seconds) noexcept { now_.store(seconds, std::memory_order_release); }

 private:
  std::atomic<double> now_;
};

}  // namespace pointloom
