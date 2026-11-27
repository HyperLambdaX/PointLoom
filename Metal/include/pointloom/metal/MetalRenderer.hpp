#pragma once

// Draws a RenderSceneSnapshot. The renderer reads nothing but the snapshot and
// the allocator's buffers (SPEC 7.3).

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include "pointloom/backend/RenderScene.hpp"
#include "pointloom/metal/MetalAllocator.hpp"

namespace pointloom::metal {

/// Background colour (sRGB values written directly; SPEC 7.4).
struct BackgroundColor {
  double r = 0.086;
  double g = 0.094;
  double b = 0.114;
};

class MetalRenderer {
 public:
  /// Throws std::runtime_error when the shader library or pipelines cannot be created.
  MetalRenderer(MTL::Device* device, MTL::PixelFormat colorFormat = MTL::PixelFormatBGRA8Unorm,
                MTL::PixelFormat depthFormat = MTL::PixelFormatDepth32Float);

  /// Encodes one frame. The caller owns the pass attachments (colour + depth);
  /// this sets their load/store actions and clear values (reverse-Z clears
  /// depth to 0 and tests with "greater").
  void encode(const RenderSceneSnapshot& snapshot, const MetalAllocator& allocator,
              MTL::CommandBuffer* commandBuffer, MTL::RenderPassDescriptor* pass) const;

  MTL::PixelFormat colorFormat() const noexcept { return colorFormat_; }
  MTL::PixelFormat depthFormat() const noexcept { return depthFormat_; }
  BackgroundColor background;

 private:
  MTL::PixelFormat colorFormat_;
  MTL::PixelFormat depthFormat_;
  NS::SharedPtr<MTL::RenderPipelineState> pointPipeline_;
  NS::SharedPtr<MTL::DepthStencilState> depthState_;
};

}  // namespace pointloom::metal
