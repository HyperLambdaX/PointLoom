#pragma once

// C++ mirror of the structs in Shaders.metal (SPEC 7.4): explicitly padded to
// 16 bytes, matrices column-major. Any change here must be made in
// Shaders.metal too; the static_asserts pin the layout.

#include <cstddef>
#include <cstdint>

#include "pointloom/render/ColorTables.hpp"

namespace pointloom::metal {

struct FrameUniforms {
  float projection[16];    // float4x4, column-major
  float viewRotation[16];  // float4x4, rotation only
  float viewportSizePx[2];  // float2
  float pointSizePx;
  float pad;
};
static_assert(sizeof(FrameUniforms) == 144);
static_assert(offsetof(FrameUniforms, projection) == 0);
static_assert(offsetof(FrameUniforms, viewRotation) == 64);
static_assert(offsetof(FrameUniforms, viewportSizePx) == 128);
static_assert(offsetof(FrameUniforms, pointSizePx) == 136);
static_assert(sizeof(FrameUniforms) % 16 == 0);

struct CloudUniforms {
  float originRel[4];   // float4: xyz = float(origin - eye), w unused
  float solidColor[4];  // float4: By Cloud colour, sRGB values in [0, 1]
  float heightLow;      // local z at the start of the height ramp
  float heightInvRange;
  float intensityLow;
  float intensityInvRange;
  float brightness;  // 1.0, or 0.35 when dimmed (applied in gamma space, SPEC 7.4)
  uint32_t colorMode;  // ColorMode
  uint32_t pickIdBase;
  uint32_t labelPalette;  // LabelPalette: 0 categorical, 1 ASPRS (resolved per cloud)
};
static_assert(sizeof(CloudUniforms) == 64);
static_assert(offsetof(CloudUniforms, originRel) == 0);
static_assert(offsetof(CloudUniforms, solidColor) == 16);
static_assert(offsetof(CloudUniforms, heightLow) == 32);
static_assert(offsetof(CloudUniforms, heightInvRange) == 36);
static_assert(offsetof(CloudUniforms, intensityLow) == 40);
static_assert(offsetof(CloudUniforms, intensityInvRange) == 44);
static_assert(offsetof(CloudUniforms, brightness) == 48);
static_assert(offsetof(CloudUniforms, colorMode) == 52);
static_assert(offsetof(CloudUniforms, pickIdBase) == 56);
static_assert(offsetof(CloudUniforms, labelPalette) == 60);
static_assert(sizeof(CloudUniforms) % 16 == 0);

/// One overlay line segment (pixels, origin top-left).
struct OverlayLineGpu {
  float p0[2];
  float p1[2];
  float color[4];  // sRGB values in [0, 1], straight alpha
  float widthPx;
  float pad[3];
};
static_assert(sizeof(OverlayLineGpu) == 48);
static_assert(offsetof(OverlayLineGpu, color) == 16);
static_assert(offsetof(OverlayLineGpu, widthPx) == 32);

struct BackgroundUniforms {
  float top[4];     // sRGB values
  float bottom[4];
  float heightPx;
  float widthPx;
  float radialStrength;
  float pad;
};
static_assert(sizeof(BackgroundUniforms) == 48);

/// Eye-Dome Lighting pass (SPEC 8.6, EdlSettings).
struct EdlUniforms {
  float viewMin[2];  // the viewport in drawable pixels, [min, max)
  float viewMax[2];
  float radiusPx;
  float strength;
  float backgroundStep;
  float slopeThreshold;
};
static_assert(sizeof(EdlUniforms) == 32);
static_assert(offsetof(EdlUniforms, radiusPx) == 16);

// The palette buffer: every ramp and palette as uchar4 (r, g, b, 255), in this order.
inline constexpr uint32_t kPaletteHeightOffset = 0;
inline constexpr uint32_t kPaletteIntensityOffset = kPaletteHeightOffset + color::kRampSize;
inline constexpr uint32_t kPaletteCategoricalOffset = kPaletteIntensityOffset + color::kRampSize;
inline constexpr uint32_t kPaletteAsprsOffset = kPaletteCategoricalOffset + color::kCategoricalSize;
inline constexpr uint32_t kPaletteEntries = kPaletteAsprsOffset + color::kAsprsSize;
static_assert(kPaletteIntensityOffset == 256 && kPaletteCategoricalOffset == 512 && kPaletteAsprsOffset == 576 &&
                  kPaletteEntries == 832,
              "Shaders.metal hard-codes these offsets");

// Buffer argument indices shared with Shaders.metal.
enum BufferIndex : uint32_t {
  kBufferPositions = 0,
  kBufferFrame = 1,
  kBufferCloud = 2,
  kBufferIntensity = 3,
  kBufferRgba = 4,
  kBufferLabel = 5,
  kBufferPalette = 6,
  kBufferOverlayLines = 0,  // overlay pipeline
};

constexpr float kDimBrightness = 0.35f;

}  // namespace pointloom::metal
