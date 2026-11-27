#pragma once

// Offscreen rendering helpers for Metal tests and the render benchmark.

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "pointloom/backend/RenderScene.hpp"
#include "pointloom/camera/Camera.hpp"
#include "pointloom/metal/MetalAllocator.hpp"
#include "pointloom/metal/MetalContext.hpp"
#include "pointloom/metal/MetalRenderer.hpp"

namespace pointloom::metal::test {

struct Image {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> bgra;  // row-major, 4 bytes per pixel (B, G, R, A)

  std::array<uint8_t, 4> at(uint32_t x, uint32_t y) const {
    const size_t i = (static_cast<size_t>(y) * width + x) * 4;
    return {bgra[i], bgra[i + 1], bgra[i + 2], bgra[i + 3]};
  }
};

/// Colour + depth render targets of a fixed size, read back after each frame.
class OffscreenTarget {
 public:
  OffscreenTarget(MetalContext& context, uint32_t width, uint32_t height);

  /// Renders the snapshot and waits for the GPU. Returns the GPU time in ms.
  double render(const MetalRenderer& renderer, MetalAllocator& allocator, const RenderSceneSnapshot& snapshot,
                Image* out);

  uint32_t width() const noexcept { return width_; }
  uint32_t height() const noexcept { return height_; }

 private:
  MetalContext& context_;
  uint32_t width_;
  uint32_t height_;
  NS::SharedPtr<MTL::Texture> color_;
  NS::SharedPtr<MTL::Texture> depth_;
  NS::SharedPtr<MTL::Buffer> readback_;
};

/// Fills viewport and camera matrices of a snapshot (no clouds).
RenderSceneSnapshot makeSnapshot(const CameraState& camera, const Viewport& viewport, float pointSizePx);

/// Adds a cloud drawn with the camera-relative transform (origin - eye in double).
DrawCloud makeCloud(AllocationId positions, uint64_t count, Vec3d origin, const CameraState& camera,
                    float heightLowLocal, float heightHighLocal);

/// Counts pixels that differ from the background colour.
size_t countForeground(const Image& image, const BackgroundColor& background);

}  // namespace pointloom::metal::test
