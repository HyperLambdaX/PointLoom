#pragma once

// C++-only entry points used by the bridge, GPU backends, tools and tests.
// Not imported into Swift.

#include <cstdint>
#include <memory>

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

}  // namespace pointloom
