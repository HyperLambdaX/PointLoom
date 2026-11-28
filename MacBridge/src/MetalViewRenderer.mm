#include "PointloomBridge/MetalViewRenderer.h"

#include <exception>
#include <utility>
#include <vector>

#include "EngineHostImpl.hpp"

namespace pointloom::mac {

static_assert(MTLPixelFormatBGRA8Unorm == static_cast<MTLPixelFormat>(MTL::PixelFormatBGRA8Unorm));
static_assert(MTLPixelFormatDepth32Float == static_cast<MTLPixelFormat>(MTL::PixelFormatDepth32Float));

id<MTLDevice> MetalViewRenderer::device(EngineHost& host) noexcept {
  if (!host.hasMetal()) return nil;
  return (__bridge id<MTLDevice>)static_cast<void*>(host.impl_->context->device());
}

MTLPixelFormat MetalViewRenderer::colorPixelFormat() noexcept { return MTLPixelFormatBGRA8Unorm; }

MTLPixelFormat MetalViewRenderer::depthPixelFormat() noexcept { return MTLPixelFormatDepth32Float; }

bool MetalViewRenderer::draw(EngineHost& host, id<CAMetalDrawable> drawable, MTLRenderPassDescriptor* pass) noexcept {
  if (!host.hasMetal() || drawable == nil || pass == nil) return false;
  EngineHost::Impl& impl = *host.impl_;
  uint64_t serial = 0;
  bool committed = false;
  try {
    @autoreleasepool {
      const RenderSceneSnapshot snapshot = buildRenderSnapshot(*impl.engine);
      MTL::CommandBuffer* commandBuffer = impl.context->queue()->commandBuffer();
      if (commandBuffer == nullptr) return false;
      serial = impl.allocator->beginFrame();
      auto* metalPass = static_cast<MTL::RenderPassDescriptor*>((__bridge void*)pass);
      auto* metalDrawable = static_cast<MTL::Drawable*>((__bridge void*)drawable);
      impl.renderer->encode(snapshot, *impl.allocator, commandBuffer, metalPass);
      // Pick passes ride along with the frame (SPEC 7.3).
      std::vector<metal::PickTicket> picks = impl.renderer->encodePicks(snapshot, *impl.allocator, commandBuffer);
      commandBuffer->presentDrawable(metalDrawable);
      // Runs on a Metal thread (ADR-013): hands the pick windows to the core's
      // event queue, then tells the allocator that buffers used by this frame
      // may be freed. EngineHost waits for every frame before destroying the
      // engine, so the engine outlives this handler.
      metal::MetalAllocator* allocator = impl.allocator.get();
      Engine* engine = impl.engine.get();
      const MTL::HandlerFunction onCompleted = [allocator, serial, engine, picks](MTL::CommandBuffer* buffer) {
        const bool ok = buffer->status() == MTL::CommandBufferStatusCompleted;
        for (const metal::PickTicket& ticket : picks) {
          try {
            PickReadback readback = metal::MetalRenderer::readPick(ticket);
            if (!ok) readback.failed = true;
            deliverPickReadback(*engine, std::move(readback));
          } catch (...) {
            // Out of memory: the core gives the pick up after its timeout.
          }
        }
        allocator->frameCompleted(serial);
      };
      commandBuffer->addCompletedHandler(onCompleted);
      commandBuffer->commit();
      committed = true;
    }
    return true;
  } catch (...) {
    if (serial != 0 && !committed) impl.allocator->frameCompleted(serial);  // never submitted
    return false;
  }
}

}  // namespace pointloom::mac
