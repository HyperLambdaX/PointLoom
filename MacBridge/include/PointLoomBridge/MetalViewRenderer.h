#pragma once

// Entry points used by the App's MTKView. Metal objects only travel between
// this bridge and the Metal backend; they never enter the core.

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include "PointLoomBridge/EngineHost.hpp"

namespace pointloom::mac {

struct MetalViewRenderer {
  /// The device the MTKView must use (the one backing the engine's buffers);
  /// nil when Metal is unavailable.
  static id<MTLDevice> _Nullable device(EngineHost& host) noexcept;
  /// Drawable format: bgra8Unorm (no _srgb); the layer's colourspace is sRGB (SPEC 7.4).
  static MTLPixelFormat colorPixelFormat() noexcept;
  /// Depth format: depth32Float, reverse-Z.
  static MTLPixelFormat depthPixelFormat() noexcept;
  /// Main thread. Asks the engine for a render snapshot, encodes it into
  /// `pass`, presents `drawable` and commits. Returns false when nothing was
  /// drawn (no Metal, no drawable or an internal error).
  static bool draw(EngineHost& host, id<CAMetalDrawable> _Nullable drawable,
                   MTLRenderPassDescriptor* _Nullable pass, uint32_t leftPx, uint32_t topPx) noexcept;
};

}  // namespace pointloom::mac
