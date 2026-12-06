#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>

#include "PointloomBridge/EngineHost.hpp"

namespace pointloom::mac {

/// Completed frames, for the performance panel's frame rate (platform
/// timing, not core logic: SPEC 3.2), and the frames still on the GPU (the
/// viewport draws a switch's first frame at once only while there is at most
/// one, ADR-023). Written on Metal's completion thread.
class FrameTimes {
 public:
  /// Frames closer together than this belong to one run of drawing.
  static constexpr double kMaxGapSeconds = 0.25;
  /// A frame rate needs a run at least this long. A short burst (a resize, a
  /// switch and its full redraw) is no rate: two frames queued on the GPU
  /// complete microseconds apart, which read as tens of thousands of fps.
  static constexpr double kMinRateSpanSeconds = 0.25;

  void submitted() noexcept { inFlight_.fetch_add(1, std::memory_order_relaxed); }
  void finished() noexcept { inFlight_.fetch_sub(1, std::memory_order_relaxed); }
  uint32_t inFlight() const noexcept { return inFlight_.load(std::memory_order_relaxed); }

  void completed(double gpuMs) { completed(gpuMs, seconds()); }
  void completed(double gpuMs, double at) {
    std::lock_guard<std::mutex> lock(mutex_);
    frames_.push_back({at, gpuMs});
    while (frames_.size() > 240) frames_.pop_front();
  }

  FrameStats stats() const { return stats(seconds()); }
  /// The latest run of consecutive frames within the last second; nothing
  /// when no frame completed for half a second (idle). The frame rate only
  /// when the run spans kMinRateSpanSeconds.
  FrameStats stats(double now) const {
    std::lock_guard<std::mutex> lock(mutex_);
    FrameStats out;
    if (frames_.empty() || now - frames_.back().at > 0.5) return out;
    size_t first = frames_.size() - 1;
    while (first > 0 && frames_[first].at - frames_[first - 1].at < kMaxGapSeconds && now - frames_[first - 1].at <= 1.0) {
      --first;
    }
    const size_t n = frames_.size() - first;
    double gpu = 0.0;
    for (size_t i = first; i < frames_.size(); ++i) gpu += frames_[i].gpuMs;
    out.frames = static_cast<uint32_t>(n);
    out.gpuMs = gpu / static_cast<double>(n);
    const double span = frames_.back().at - frames_[first].at;
    if (n >= 2 && span >= kMinRateSpanSeconds) {
      out.frameIntervalMs = span * 1000.0 / static_cast<double>(n - 1);
      out.framesPerSecond = static_cast<double>(n - 1) / span;
    }
    return out;
  }

 private:
  struct Frame {
    double at = 0.0;
    double gpuMs = 0.0;
  };
  static double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  mutable std::mutex mutex_;
  std::deque<Frame> frames_;
  std::atomic<uint32_t> inFlight_{0};
};

}  // namespace pointloom::mac
