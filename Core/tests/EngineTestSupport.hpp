#pragma once

// Helpers for driving an Engine in tests without sleeping: background results
// are awaited through the event callback, time comes from a ManualClock.

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>

#include "facade/EngineImpl.hpp"
#include "pointloom/Clock.hpp"
#include "pointloom/backend/EngineBackend.hpp"

namespace pointloom::test {

/// The debug synthetic cloud has positions, intensity, colour and labels.
inline constexpr size_t kSyntheticBuffers = 4;
inline constexpr size_t kSyntheticBytesPerPoint =
    sizeof(PackedPosition) + sizeof(IntensityValue) + sizeof(Rgba8) + sizeof(LabelValue);

class EventRecorder {
 public:
  static void callback(void* ctx, EventKind kind) { static_cast<EventRecorder*>(ctx)->record(kind); }

  void record(EventKind kind) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (kind == EventKind::PendingWork) ++pending_;
    if (kind == EventKind::NeedsRedraw) ++redraws_;
    cv_.notify_all();
  }

  /// Waits (bounded) until at least `count` PendingWork signals arrived.
  bool waitForPending(int count, std::chrono::milliseconds timeout = std::chrono::seconds(20)) {
    std::unique_lock<std::mutex> lock(mutex_);
    return cv_.wait_for(lock, timeout, [&] { return pending_ >= count; });
  }

  int pending() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_;
  }
  int redraws() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return redraws_;
  }

 private:
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  int pending_ = 0;
  int redraws_ = 0;
};

struct EngineFixture {
  ManualClock clock{1000.0};
  HeapAllocator heap;
  EventRecorder events;
  std::unique_ptr<Engine> engine;

  explicit EngineFixture(uint32_t workers = 2) {
    EngineConfig config;
    config.physicalMemoryBytes = 16ull << 30;
    config.allocator = &heap;
    config.clock = &clock;
    config.workerThreads = workers;
    engine = makeEngine(config);
    engine->setEventCallback(&EventRecorder::callback, &events);
    engine->setViewport(1600, 1000, 2.0f);
  }

  ~EngineFixture() {
    if (engine) {
      engine->setEventCallback(nullptr, nullptr);
      engine->shutdown();
    }
  }

  Engine::Impl& impl() { return engineImpl(*engine); }

  /// Pumps events until `done()` holds, waiting for background signals.
  bool pumpUntil(const std::function<bool()>& done) {
    for (int i = 0; i < 1000; ++i) {
      const int seen = events.pending();
      engine->processPendingEvents();
      if (done()) return true;
      if (!events.waitForPending(seen + 1)) return false;
    }
    return false;
  }

  /// Lets every pending timer run (the pivot marker's fade-out and the like),
  /// advancing the clock to each deadline in turn.
  void settleTimers() {
    for (int i = 0; i < 100; ++i) {
      const double wait = engine->nextDeadline();
      if (wait < 0.0) return;
      clock.advance(wait + 1e-6);
      engine->processPendingEvents();
    }
  }

  /// Loads a synthetic cloud and waits until it is displayed and nothing is in flight.
  bool loadSynthetic(uint32_t points) {
    engine->debugLoadSyntheticCloud(points);
    return pumpUntil([&] {
      const UiSnapshot s = engine->snapshot();
      return s.hasData && s.hud.status == LoadStatus::Idle && s.hud.loadedPointCount == points;
    });
  }
};

}  // namespace pointloom::test
