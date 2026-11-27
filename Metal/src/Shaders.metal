// Point rendering (SPEC 7.4 / 8.6). Kept deliberately simple: no argument
// buffers, no mesh shaders.
//
// Coordinate chain: positions are float32 local coordinates (world - origin).
// The CPU computes originRel = float(origin - eye) in double, so the shader
// only ever adds small numbers. Never subtract two large floats here.
//
// Colour: the drawable is bgra8Unorm with an sRGB CAMetalLayer colourspace, so
// the shader outputs sRGB-encoded values directly (no linearisation).

#include <metal_stdlib>
using namespace metal;

// Must match ShaderTypes.hpp.
struct FrameUniforms {
  float4x4 projection;
  float4x4 viewRotation;
  float pointSizePx;
  float pad0;
  float pad1;
  float pad2;
};

struct CloudUniforms {
  float4 originRel;
  float heightLow;
  float heightInvRange;
  float brightness;
  uint pickIdBase;
};

struct PointOut {
  float4 position [[position]];
  float pointSize [[point_size]];
  float4 color;
};

// Simple blue -> cyan -> green -> yellow -> red ramp (sRGB values). The full
// set of colour modes and perceptual ramps arrives in M3.
static float3 heightRamp(float t) {
  const float3 stops[5] = {
    float3(0.18, 0.25, 0.85),
    float3(0.10, 0.75, 0.90),
    float3(0.30, 0.85, 0.35),
    float3(0.98, 0.85, 0.20),
    float3(0.90, 0.25, 0.15),
  };
  const float x = saturate(t) * 4.0;
  const int i = min(int(x), 3);
  return mix(stops[i], stops[i + 1], x - float(i));
}

vertex PointOut pointVertex(uint vid [[vertex_id]],
                            const device packed_float3* positions [[buffer(0)]],
                            constant FrameUniforms& frame [[buffer(1)]],
                            constant CloudUniforms& cloud [[buffer(2)]]) {
  const float3 local = float3(positions[vid]);
  const float3 rel = local + cloud.originRel.xyz;
  const float3 view = (frame.viewRotation * float4(rel, 0.0)).xyz;

  PointOut out;
  out.position = frame.projection * float4(view, 1.0);
  out.pointSize = frame.pointSizePx;
  const float t = (local.z - cloud.heightLow) * cloud.heightInvRange;
  out.color = float4(heightRamp(t) * cloud.brightness, 1.0);
  return out;
}

// Square points. Round points for large sizes (via [[point_coord]] + discard)
// come in M3; discard is avoided for small points because it defeats hidden
// surface removal on Apple GPUs.
fragment float4 pointFragment(PointOut in [[stage_in]]) {
  return in.color;
}
