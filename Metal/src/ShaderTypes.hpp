#pragma once

// C++ mirror of the uniform structs in Shaders.metal (SPEC 7.4): explicitly
// padded to 16 bytes, matrices column-major. Any change here must be made in
// Shaders.metal too; the static_asserts pin the layout.

#include <cstddef>
#include <cstdint>

namespace pointloom::metal {

struct FrameUniforms {
  float projection[16];    // float4x4, column-major
  float viewRotation[16];  // float4x4, rotation only
  float pointSizePx;
  float pad0;
  float pad1;
  float pad2;
};
static_assert(sizeof(FrameUniforms) == 144);
static_assert(offsetof(FrameUniforms, projection) == 0);
static_assert(offsetof(FrameUniforms, viewRotation) == 64);
static_assert(offsetof(FrameUniforms, pointSizePx) == 128);
static_assert(sizeof(FrameUniforms) % 16 == 0);

struct CloudUniforms {
  float originRel[4];  // float4: xyz = float(origin - eye), w unused
  float heightLow;     // local z mapped to the start of the colour ramp
  float heightInvRange;
  float brightness;  // 1.0, or 0.35 when dimmed (applied in gamma space, SPEC 7.4)
  uint32_t pickIdBase;
};
static_assert(sizeof(CloudUniforms) == 32);
static_assert(offsetof(CloudUniforms, originRel) == 0);
static_assert(offsetof(CloudUniforms, heightLow) == 16);
static_assert(offsetof(CloudUniforms, heightInvRange) == 20);
static_assert(offsetof(CloudUniforms, brightness) == 24);
static_assert(offsetof(CloudUniforms, pickIdBase) == 28);

// Buffer argument indices shared with Shaders.metal.
enum BufferIndex : uint32_t {
  kBufferPositions = 0,
  kBufferFrame = 1,
  kBufferCloud = 2,
};

constexpr float kDimBrightness = 0.35f;

}  // namespace pointloom::metal
