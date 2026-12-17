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
  depthDesc->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);  // Eye-Dome Lighting reads it
  depthDesc->setStorageMode(MTL::StorageModePrivate);
  depth_ = NS::TransferPtr(device->newTexture(depthDesc.get()));

  readback_ = NS::TransferPtr(device->newBuffer(static_cast<NS::UInteger>(width) * height * 4,
                                                MTL::ResourceStorageModeShared));
  if (!color_ || !depth_ || !readback_) throw std::runtime_error("cannot create offscreen targets");
}

double OffscreenTarget::render(MetalRenderer& renderer, MetalAllocator& allocator,
                               const RenderSceneSnapshot& snapshot, Image* out, std::vector<PickReadback>* picks,
                               uint32_t leftPx, uint32_t topPx) {
  NS::SharedPtr<NS::AutoreleasePool> pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
  MTL::CommandBuffer* cmd = context_.queue()->commandBuffer();
  NS::SharedPtr<MTL::RenderPassDescriptor> pass = NS::TransferPtr(MTL::RenderPassDescriptor::alloc()->init());
  pass->colorAttachments()->object(0)->setTexture(color_.get());
  pass->depthAttachment()->setTexture(depth_.get());

  const uint64_t serial = allocator.beginFrame();
  renderer.encode(snapshot, allocator, cmd, pass.get(), leftPx, topPx);
  std::vector<PickTicket> tickets;
  if (picks != nullptr) tickets = renderer.encodePicks(snapshot, allocator, cmd);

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
  if (picks != nullptr) {
    picks->clear();
    for (const PickTicket& t : tickets) picks->push_back(MetalRenderer::readPick(t));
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
  snap.roundPoints = pointSizePx > kRoundPointMinPx;
  return snap;
}

DrawCloud makeCloud(AllocationId positions, uint64_t count, Vec3d origin, const CameraState& camera,
                    float heightLowLocal, float heightHighLocal) {
  DrawCloud cloud;
  cloud.positions = positions;
  cloud.pointCount = count;
  cloud.pickPointCount = count;
  cloud.colorMode = ColorMode::Height;
  const Vec3d offset = origin - camera.eyeWorld;  // double, then float
  cloud.originRel[0] = static_cast<float>(offset.x);
  cloud.originRel[1] = static_cast<float>(offset.y);
  cloud.originRel[2] = static_cast<float>(offset.z);
  cloud.heightLowLocal = heightLowLocal;
  cloud.heightHighLocal = heightHighLocal;
  return cloud;
}

bool isForeground(const Image& image, uint32_t x, uint32_t y, const Background& background) {
  const BackgroundColor c = background.at(y, image.height);
  const auto px = image.at(x, y);  // B, G, R, A
  return std::abs(px[0] - static_cast<int>(std::lround(c.b * 255.0))) > 2 ||
         std::abs(px[1] - static_cast<int>(std::lround(c.g * 255.0))) > 2 ||
         std::abs(px[2] - static_cast<int>(std::lround(c.r * 255.0))) > 2;
}

size_t countForeground(const Image& image, const Background& background) {
  size_t count = 0;
  for (uint32_t y = 0; y < image.height; ++y) {
    for (uint32_t x = 0; x < image.width; ++x) count += isForeground(image, x, y, background) ? 1 : 0;
  }
  return count;
}

}  // namespace pointloom::metal::test
