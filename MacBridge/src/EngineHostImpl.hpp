#pragma once

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <memory>
#include <mutex>

#include "FrameTimes.hpp"
#include "PointLoomBridge/EngineHost.hpp"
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

struct EngineHost::Impl {
  std::unique_ptr<metal::MetalContext> context;
  std::unique_ptr<metal::MetalAllocator> allocator;
  std::unique_ptr<metal::MetalRenderer> renderer;
  std::unique_ptr<Engine> engine;
  std::shared_ptr<PresentGate> presentGate = std::make_shared<PresentGate>();
  std::shared_ptr<FrameTimes> frameTimes = std::make_shared<FrameTimes>();
};

}  // namespace pointloom::mac
