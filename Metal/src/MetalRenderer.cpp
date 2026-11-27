#include "pointloom/metal/MetalRenderer.hpp"

#include <dispatch/dispatch.h>

#include <cstring>
#include <stdexcept>
#include <string>

#include "ShaderTypes.hpp"

namespace pointloom::metal {

// Defined in the generated PointloomShaderLibrary.cpp (embedded .metallib).
extern const uint8_t kShaderLibrary[];
extern const size_t kShaderLibrarySize;

namespace {

std::string describe(NS::Error* error) {
  if (error == nullptr || error->localizedDescription() == nullptr) return "unknown error";
  return error->localizedDescription()->utf8String();
}

NS::SharedPtr<MTL::Library> loadEmbeddedLibrary(MTL::Device* device) {
  dispatch_data_t data = dispatch_data_create(kShaderLibrary, kShaderLibrarySize, nullptr,
                                              DISPATCH_DATA_DESTRUCTOR_DEFAULT);
  NS::Error* error = nullptr;
  NS::SharedPtr<MTL::Library> library = NS::TransferPtr(device->newLibrary(data, &error));
  dispatch_release(data);
  if (!library) throw std::runtime_error("cannot load the embedded Metal library: " + describe(error));
  return library;
}

NS::SharedPtr<MTL::Function> function(MTL::Library* library, const char* name) {
  NS::SharedPtr<MTL::Function> fn =
      NS::TransferPtr(library->newFunction(NS::String::string(name, NS::UTF8StringEncoding)));
  if (!fn) throw std::runtime_error(std::string("missing shader function ") + name);
  return fn;
}

}  // namespace

MetalRenderer::MetalRenderer(MTL::Device* device, MTL::PixelFormat colorFormat, MTL::PixelFormat depthFormat)
    : colorFormat_(colorFormat), depthFormat_(depthFormat) {
  NS::SharedPtr<NS::AutoreleasePool> pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
  NS::SharedPtr<MTL::Library> library = loadEmbeddedLibrary(device);
  NS::SharedPtr<MTL::Function> vertexFn = function(library.get(), "pointVertex");
  NS::SharedPtr<MTL::Function> fragmentFn = function(library.get(), "pointFragment");

  NS::SharedPtr<MTL::RenderPipelineDescriptor> desc = NS::TransferPtr(MTL::RenderPipelineDescriptor::alloc()->init());
  desc->setLabel(NS::String::string("Pointloom points", NS::UTF8StringEncoding));
  desc->setVertexFunction(vertexFn.get());
  desc->setFragmentFunction(fragmentFn.get());
  desc->colorAttachments()->object(0)->setPixelFormat(colorFormat_);
  desc->setDepthAttachmentPixelFormat(depthFormat_);
  NS::Error* error = nullptr;
  pointPipeline_ = NS::TransferPtr(device->newRenderPipelineState(desc.get(), &error));
  if (!pointPipeline_) throw std::runtime_error("cannot create the point pipeline: " + describe(error));

  NS::SharedPtr<MTL::DepthStencilDescriptor> depthDesc = NS::TransferPtr(MTL::DepthStencilDescriptor::alloc()->init());
  depthDesc->setDepthCompareFunction(MTL::CompareFunctionGreater);  // reverse-Z
  depthDesc->setDepthWriteEnabled(true);
  depthState_ = NS::TransferPtr(device->newDepthStencilState(depthDesc.get()));
  if (!depthState_) throw std::runtime_error("cannot create the depth state");
}

void MetalRenderer::encode(const RenderSceneSnapshot& snapshot, const MetalAllocator& allocator,
                           MTL::CommandBuffer* commandBuffer, MTL::RenderPassDescriptor* pass) const {
  MTL::RenderPassColorAttachmentDescriptor* color = pass->colorAttachments()->object(0);
  color->setLoadAction(MTL::LoadActionClear);
  color->setStoreAction(MTL::StoreActionStore);
  color->setClearColor(MTL::ClearColor::Make(background.r, background.g, background.b, 1.0));
  MTL::RenderPassDepthAttachmentDescriptor* depth = pass->depthAttachment();
  depth->setLoadAction(MTL::LoadActionClear);
  depth->setStoreAction(MTL::StoreActionDontCare);
  depth->setClearDepth(0.0);  // reverse-Z: far is 0

  MTL::RenderCommandEncoder* encoder = commandBuffer->renderCommandEncoder(pass);
  if (encoder == nullptr) return;
  encoder->setLabel(NS::String::string("Pointloom frame", NS::UTF8StringEncoding));

  if (!snapshot.clouds.empty()) {
    encoder->setRenderPipelineState(pointPipeline_.get());
    encoder->setDepthStencilState(depthState_.get());

    FrameUniforms frame{};
    std::memcpy(frame.projection, snapshot.projection.m, sizeof(frame.projection));
    std::memcpy(frame.viewRotation, snapshot.viewRotation.m, sizeof(frame.viewRotation));
    frame.pointSizePx = snapshot.pointSizePx;
    encoder->setVertexBytes(&frame, sizeof(frame), kBufferFrame);

    for (const DrawCloud& cloud : snapshot.clouds) {
      MTL::Buffer* positions = allocator.buffer(cloud.positions);
      if (positions == nullptr || cloud.pointCount == 0) continue;
      const uint64_t capacity = positions->length() / sizeof(PackedPosition);
      const uint64_t count = cloud.pointCount < capacity ? cloud.pointCount : capacity;

      CloudUniforms uniforms{};
      uniforms.originRel[0] = cloud.originRel[0];
      uniforms.originRel[1] = cloud.originRel[1];
      uniforms.originRel[2] = cloud.originRel[2];
      uniforms.heightLow = cloud.heightLowLocal;
      const float range = cloud.heightHighLocal - cloud.heightLowLocal;
      uniforms.heightInvRange = range > 0.0f ? 1.0f / range : 1.0f;
      uniforms.brightness = cloud.dimmed ? kDimBrightness : 1.0f;
      uniforms.pickIdBase = cloud.pickIdBase;

      encoder->setVertexBuffer(positions, 0, kBufferPositions);
      encoder->setVertexBytes(&uniforms, sizeof(uniforms), kBufferCloud);
      encoder->drawPrimitives(MTL::PrimitiveTypePoint, NS::UInteger(0), NS::UInteger(count));
    }
  }
  encoder->endEncoding();
}

}  // namespace pointloom::metal
