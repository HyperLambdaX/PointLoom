#pragma once

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>

#include "PointloomBridge/EngineHost.hpp"
#include "pointloom/backend/EngineBackend.hpp"
#include "pointloom/metal/MetalAllocator.hpp"
#include "pointloom/metal/MetalContext.hpp"
#include "pointloom/metal/MetalRenderer.hpp"

namespace pointloom::mac {

/// Lets a drawable's presented handler (any thread, possibly after the frame
/// completed) reach the engine only while it exists.
struct PresentGate {
  std::mutex mutex;
  Engine* engine = nullptr;

  void framePresented(uint64_t frameId, bool onScreen) {
    std::lock_guard<std::mutex> lock(mutex);
    if (engine != nullptr) deliverFramePresented(*engine, frameId, onScreen);
  }
  void close() {
    std::lock_guard<std::mutex> lock(mutex);
    engine = nullptr;
  }
};

/// Completed frames, for the performance panel's frame rate (platform
/// timing, not core logic: SPEC 3.2), and the frames still on the GPU (the
/// viewport draws a switch's first frame at once only while there is at most
/// one, ADR-023). Written on Metal's completion thread.
class FrameTimes {
 public:
  void submitted() noexcept { inFlight_.fetch_add(1, std::memory_order_relaxed); }
  void finished() noexcept { inFlight_.fetch_sub(1, std::memory_order_relaxed); }
  uint32_t inFlight() const noexcept { return inFlight_.load(std::memory_order_relaxed); }

  void completed(double gpuMs) {
    const double now = seconds();
    std::lock_guard<std::mutex> lock(mutex_);
    frames_.push_back({now, gpuMs});
    while (frames_.size() > 240) frames_.pop_front();
  }

  /// The latest run of consecutive frames (gaps under 0.25 s) within the last
  /// second; nothing when no frame completed for half a second (idle).
  FrameStats stats() const {
    const double now = seconds();
    std::lock_guard<std::mutex> lock(mutex_);
    FrameStats out;
    if (frames_.empty() || now - frames_.back().at > 0.5) return out;
    size_t first = frames_.size() - 1;
    while (first > 0 && frames_[first].at - frames_[first - 1].at < 0.25 && now - frames_[first - 1].at <= 1.0) --first;
    const size_t n = frames_.size() - first;
    double gpu = 0.0;
    for (size_t i = first; i < frames_.size(); ++i) gpu += frames_[i].gpuMs;
    out.frames = static_cast<uint32_t>(n);
    out.gpuMs = gpu / static_cast<double>(n);
    if (n >= 2) {
      const double span = frames_.back().at - frames_[first].at;
      out.frameIntervalMs = span * 1000.0 / static_cast<double>(n - 1);
      out.framesPerSecond = span > 0.0 ? static_cast<double>(n - 1) / span : 0.0;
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

struct EngineHost::Impl {
  std::unique_ptr<metal::MetalContext> context;
  std::unique_ptr<metal::MetalAllocator> allocator;
  std::unique_ptr<metal::MetalRenderer> renderer;
  std::unique_ptr<Engine> engine;
  std::shared_ptr<PresentGate> presentGate = std::make_shared<PresentGate>();
  std::shared_ptr<FrameTimes> frameTimes = std::make_shared<FrameTimes>();
};

}  // namespace pointloom::mac
