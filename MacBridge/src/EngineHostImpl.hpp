#pragma once

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <memory>

#include "PointloomBridge/EngineHost.hpp"
#include "pointloom/backend/EngineBackend.hpp"
#include "pointloom/metal/MetalAllocator.hpp"
#include "pointloom/metal/MetalContext.hpp"
#include "pointloom/metal/MetalRenderer.hpp"

namespace pointloom::mac {

struct EngineHost::Impl {
  std::unique_ptr<metal::MetalContext> context;
  std::unique_ptr<metal::MetalAllocator> allocator;
  std::unique_ptr<metal::MetalRenderer> renderer;
  std::unique_ptr<Engine> engine;
};

}  // namespace pointloom::mac
