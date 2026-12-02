#pragma once

// C++-only entry points used by the bridge, GPU backends, tools and tests.
// Not imported into Swift.

#include <cstdint>
#include <memory>
#include <vector>

#include "pointloom/Clock.hpp"
#include "pointloom/Facade.hpp"
#include "pointloom/backend/GpuAllocator.hpp"
#include "pointloom/backend/RenderScene.hpp"

namespace pointloom {

class TaskExecutor;  // see Core/src/runtime/TaskRunner.hpp

struct EngineConfig {
  /// Physical memory of the machine; used for the default memory budget.
  uint64_t physicalMemoryBytes = 0;
  /// GPU allocator provided by a backend. Not owned; must outlive the Engine.
  /// nullptr means plain heap memory owned by the Engine.
  GpuAllocator* allocator = nullptr;
  /// Time source. Not owned; must outlive the Engine. nullptr means steady_clock.
  const Clock* clock = nullptr;
  /// Background worker threads for generation / decoding.
  uint32_t workerThreads = 2;
  /// Background threads for folder scans, header reads and stat (SPEC 8.4).
  uint32_t ioThreads = 8;
  /// Tests only: run background jobs on these executors (not owned) instead
  /// of thread pools, to control when and in which order they finish.
  TaskExecutor* decodeExecutor = nullptr;
  TaskExecutor* ioExecutor = nullptr;
};

/// Creates an Engine. Throws on failure (callers at the Swift boundary catch).
std::unique_ptr<Engine> makeEngine(const EngineConfig& config);

/// Builds the render snapshot for the next frame (main thread). Advances
/// clock-driven animations. Never throws; returns an empty snapshot on error.
RenderSceneSnapshot buildRenderSnapshot(Engine& engine) noexcept;

/// The ID window of a pick pass, read back by a GPU backend (SPEC 7.3).
struct PickReadback {
  uint64_t pickRequestId = 0;
  uint64_t viewRequestId = 0;
  /// The window in viewport pixels (clipped to the viewport), row-major ids:
  /// the global pick id of the front-most point, 0 where no point was drawn.
  uint32_t originXPx = 0;
  uint32_t originYPx = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint32_t> ids;
  /// The GPU could not render or read the window.
  bool failed = false;
};

/// Hands a pick result to the core. Callable from any thread (a Metal
/// completion handler): it only enqueues; the main thread validates the
/// result in processPendingEvents() (ADR-013).
void deliverPickReadback(Engine& engine, PickReadback readback) noexcept;

/// Tells the core that frame `frameId` (RenderSceneSnapshot::frameId) reached
/// the screen. Callable from any thread (a drawable's presented handler): it
/// reads the engine's clock and enqueues only. Used to measure the time from
/// a file switch to its first frame on screen. `onScreen` is false when the
/// system reports that the frame was not actually shown (presented time 0:
/// the window was hidden, the display asleep); the handler then runs right
/// after the GPU finished, so the measurement does not include the display.
void deliverFramePresented(Engine& engine, uint64_t frameId, bool onScreen = true) noexcept;

}  // namespace pointloom
