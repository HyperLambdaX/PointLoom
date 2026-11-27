#include "MetalTestSupport.hpp"

#include <cmath>
#include <cstring>
#include <stdexcept>

namespace pointloom::metal::test {

OffscreenTarget::OffscreenTarget(MetalContext& context, uint32_t width, uint32_t height)
    : context_(context), width_(width), height_(height) {
  MTL::Device* device = context.device();
  NS::SharedPtr<MTL::TextureDescriptor> colorDesc = NS::RetainPtr(
      MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGRA8Unorm, width, height, false));
  colorDesc->setUsage(MTL::TextureUsageRenderTarget);
  colorDesc->setStorageMode(MTL::StorageModePrivate);
  color_ = NS::TransferPtr(device->newTexture(colorDesc.get()));

  NS::SharedPtr<MTL::TextureDescriptor> depthDesc = NS::RetainPtr(
      MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatDepth32Float, width, height, false));
  depthDesc->setUsage(MTL::TextureUsageRenderTarget);
  depthDesc->setStorageMode(MTL::StorageModePrivate);
  depth_ = NS::TransferPtr(device->newTexture(depthDesc.get()));

  readback_ = NS::TransferPtr(device->newBuffer(static_cast<NS::UInteger>(width) * height * 4,
                                                MTL::ResourceStorageModeShared));
  if (!color_ || !depth_ || !readback_) throw std::runtime_error("cannot create offscreen targets");
}

double OffscreenTarget::render(const MetalRenderer& renderer, MetalAllocator& allocator,
                               const RenderSceneSnapshot& snapshot, Image* out) {
  NS::SharedPtr<NS::AutoreleasePool> pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
  MTL::CommandBuffer* cmd = context_.queue()->commandBuffer();
  NS::SharedPtr<MTL::RenderPassDescriptor> pass = NS::TransferPtr(MTL::RenderPassDescriptor::alloc()->init());
  pass->colorAttachments()->object(0)->setTexture(color_.get());
  pass->depthAttachment()->setTexture(depth_.get());

  const uint64_t serial = allocator.beginFrame();
  renderer.encode(snapshot, allocator, cmd, pass.get());

  if (out != nullptr) {
    MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
    blit->copyFromTexture(color_.get(), 0, 0, MTL::Origin::Make(0, 0, 0), MTL::Size::Make(width_, height_, 1),
                          readback_.get(), 0, static_cast<NS::UInteger>(width_) * 4,
                          static_cast<NS::UInteger>(width_) * height_ * 4);
    blit->endEncoding();
  }
  cmd->addCompletedHandler([&allocator, serial](MTL::CommandBuffer*) { allocator.frameCompleted(serial); });
  cmd->commit();
  cmd->waitUntilCompleted();
  allocator.waitForAllFrames();
  if (cmd->status() != MTL::CommandBufferStatusCompleted) throw std::runtime_error("command buffer failed");

  if (out != nullptr) {
    out->width = width_;
    out->height = height_;
    out->bgra.resize(static_cast<size_t>(width_) * height_ * 4);
    std::memcpy(out->bgra.data(), readback_->contents(), out->bgra.size());
  }
  return (cmd->GPUEndTime() - cmd->GPUStartTime()) * 1000.0;
}

RenderSceneSnapshot makeSnapshot(const CameraState& camera, const Viewport& viewport, float pointSizePx) {
  RenderSceneSnapshot snap;
  snap.viewportWidthPx = static_cast<uint32_t>(viewport.widthPx);
  snap.viewportHeightPx = static_cast<uint32_t>(viewport.heightPx);
  snap.viewRotation = toColumnMajor(camera::viewRotation(camera));
  snap.projection = toColumnMajor(camera::projection(camera, viewport));
  snap.pointSizePx = pointSizePx;
  return snap;
}

DrawCloud makeCloud(AllocationId positions, uint64_t count, Vec3d origin, const CameraState& camera,
                    float heightLowLocal, float heightHighLocal) {
  DrawCloud cloud;
  cloud.positions = positions;
  cloud.pointCount = count;
  const Vec3d offset = origin - camera.eyeWorld;  // double, then float
  cloud.originRel[0] = static_cast<float>(offset.x);
  cloud.originRel[1] = static_cast<float>(offset.y);
  cloud.originRel[2] = static_cast<float>(offset.z);
  cloud.heightLowLocal = heightLowLocal;
  cloud.heightHighLocal = heightHighLocal;
  return cloud;
}

size_t countForeground(const Image& image, const BackgroundColor& background) {
  const int bb = static_cast<int>(std::lround(background.b * 255.0));
  const int bg = static_cast<int>(std::lround(background.g * 255.0));
  const int br = static_cast<int>(std::lround(background.r * 255.0));
  size_t count = 0;
  for (size_t i = 0; i + 3 < image.bgra.size(); i += 4) {
    if (std::abs(image.bgra[i] - bb) > 2 || std::abs(image.bgra[i + 1] - bg) > 2 ||
        std::abs(image.bgra[i + 2] - br) > 2) {
      ++count;
    }
  }
  return count;
}

}  // namespace pointloom::metal::test
