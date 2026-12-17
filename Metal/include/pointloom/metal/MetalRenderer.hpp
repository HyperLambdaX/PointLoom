#pragma once

// Draws a RenderSceneSnapshot and renders its pick passes. The renderer reads
// nothing but the snapshot and the allocator's buffers (SPEC 7.3).

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <vector>

#include "pointloom/backend/EngineBackend.hpp"
#include "pointloom/backend/RenderScene.hpp"
#include "pointloom/metal/MetalAllocator.hpp"

namespace pointloom::metal {

/// sRGB values written directly (SPEC 7.4).
struct BackgroundColor {
  double r = 0.0;
  double g = 0.0;
  double b = 0.0;
};

/// The viewport background: a vertical gradient (SPEC 8.6).
struct Background {
  BackgroundColor top{0x1C / 255.0, 0x1F / 255.0, 0x26 / 255.0};
  BackgroundColor bottom{0x0E / 255.0, 0x10 / 255.0, 0x14 / 255.0};

  static Background solid(BackgroundColor color) { return Background{color, color}; }
  /// The colour at pixel row `y` (its centre) of a viewport `height` pixels tall.
  BackgroundColor at(double y, double height) const noexcept;
};

/// A pick pass encoded with a frame. Read it with readPick() once the command
/// buffer has completed.
struct PickTicket {
  PickReadback header;  // everything but the ids
  NS::SharedPtr<MTL::Buffer> buffer;  // width * height uint32, row-major
};

class MetalRenderer {
 public:
  /// Throws std::runtime_error when the shader library or pipelines cannot be created.
  MetalRenderer(MTL::Device* device, MTL::PixelFormat colorFormat = MTL::PixelFormatBGRA8Unorm,
                MTL::PixelFormat depthFormat = MTL::PixelFormatDepth32Float);

  /// Encodes one frame: background, points, overlays. The caller owns the pass
  /// attachments (colour + depth); this sets their load/store actions and
  /// clear values (reverse-Z clears depth to 0 and tests with "greater").
  /// With Eye-Dome Lighting on, the depth attachment must be shader-readable
  /// (MTLTextureUsageShaderRead, not memoryless); otherwise the pass is skipped.
  /// The snapshot uses local pixels. Only the display pass offsets it into the window.
  void encode(const RenderSceneSnapshot& snapshot, const MetalAllocator& allocator,
              MTL::CommandBuffer* commandBuffer, MTL::RenderPassDescriptor* pass,
              uint32_t leftPx = 0, uint32_t topPx = 0) const;

  /// Encodes the snapshot's pick passes into `commandBuffer` (after the frame):
  /// the ids of the N x N window around each target, with the frame's
  /// transform, point size, round cut and reverse-Z depth test, every loaded
  /// point (SPEC 7.3). Main thread.
  std::vector<PickTicket> encodePicks(const RenderSceneSnapshot& snapshot, const MetalAllocator& allocator,
                                      MTL::CommandBuffer* commandBuffer);

  /// The ids of a completed pick pass. Any thread (a completion handler).
  static PickReadback readPick(const PickTicket& ticket);

  MTL::PixelFormat colorFormat() const noexcept { return colorFormat_; }
  MTL::PixelFormat depthFormat() const noexcept { return depthFormat_; }
  Background background;
  Background lightBackground;  // both set from the core's themes (ColorTables)
  const Background& backgroundFor(CanvasTheme theme) const noexcept {
    return theme == CanvasTheme::Light ? lightBackground : background;
  }

 private:
  bool ensurePickTargets(uint32_t width, uint32_t height);

  NS::SharedPtr<MTL::Device> device_;
  MTL::PixelFormat colorFormat_;
  MTL::PixelFormat depthFormat_;
  NS::SharedPtr<MTL::RenderPipelineState> pointSquare_;
  NS::SharedPtr<MTL::RenderPipelineState> pointRound_;
  NS::SharedPtr<MTL::RenderPipelineState> pickSquare_;
  NS::SharedPtr<MTL::RenderPipelineState> pickRound_;
  NS::SharedPtr<MTL::RenderPipelineState> backgroundPipeline_;
  NS::SharedPtr<MTL::RenderPipelineState> overlayPipeline_;
  // The Eye-Dome Lighting pass and the overlays after it: colour only, no depth attachment.
  NS::SharedPtr<MTL::RenderPipelineState> edlPipeline_;
  NS::SharedPtr<MTL::RenderPipelineState> overlayPostPipeline_;
  NS::SharedPtr<MTL::DepthStencilState> depthTest_;         // greater, writes (reverse-Z, single/first cloud)
  NS::SharedPtr<MTL::DepthStencilState> depthTestOverlay_;  // greater-equal, writes (later overlay clouds)
  NS::SharedPtr<MTL::DepthStencilState> depthIgnore_;  // always, no writes
  NS::SharedPtr<MTL::Buffer> palette_;       // dark ramps and palettes (ColorTables)
  NS::SharedPtr<MTL::Buffer> paletteLight_;  // light ramps and palettes (ColorTables)
  NS::SharedPtr<MTL::Buffer> empty_;    // bound in place of attributes a cloud lacks
  NS::SharedPtr<MTL::Texture> pickIds_;
  NS::SharedPtr<MTL::Texture> pickDepth_;
};

}  // namespace pointloom::metal
