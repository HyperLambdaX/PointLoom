#include "PointLoomBridge/MetalViewRenderer.h"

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

bool MetalViewRenderer::draw(EngineHost& host, id<CAMetalDrawable> drawable, MTLRenderPassDescriptor* pass,
                             uint32_t leftPx, uint32_t topPx) noexcept {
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
      impl.renderer->encode(snapshot, *impl.allocator, commandBuffer, metalPass, leftPx, topPx);
      // Pick passes ride along with the frame (SPEC 7.3).
      std::vector<metal::PickTicket> picks = impl.renderer->encodePicks(snapshot, *impl.allocator, commandBuffer);
      // When the frame is on screen the core learns it (switch-to-frame time).
      if (!snapshot.clouds.empty()) {
        std::shared_ptr<PresentGate> gate = impl.presentGate;
        const uint64_t frameId = snapshot.frameId;
        const MTL::DrawablePresentedHandlerFunction onPresented = [gate, frameId](MTL::Drawable* drawable) {
          try {
            gate->framePresented(frameId, drawable->presentedTime() > 0.0);
          } catch (...) {
          }
        };
        metalDrawable->addPresentedHandler(onPresented);
      }
      commandBuffer->presentDrawable(metalDrawable);
      // Runs on a Metal thread (ADR-013): hands the pick windows to the core's
      // event queue, then tells the allocator that buffers used by this frame
      // may be freed. EngineHost waits for every frame before destroying the
      // engine, so the engine outlives this handler.
      metal::MetalAllocator* allocator = impl.allocator.get();
      Engine* engine = impl.engine.get();
      std::shared_ptr<FrameTimes> frameTimes = impl.frameTimes;
      const MTL::HandlerFunction onCompleted = [allocator, serial, engine, picks, frameTimes](MTL::CommandBuffer* buffer) {
        const bool ok = buffer->status() == MTL::CommandBufferStatusCompleted;
        if (ok) {
          try {
            frameTimes->completed((buffer->GPUEndTime() - buffer->GPUStartTime()) * 1000.0);
          } catch (...) {
          }
        }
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
        frameTimes->finished();
      };
      commandBuffer->addCompletedHandler(onCompleted);
      impl.frameTimes->submitted();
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
