// Point rendering (SPEC 7.4 / 8.6). Kept deliberately simple: no argument
// buffers, no mesh shaders.
//
// Coordinate chain: positions are float32 local coordinates (world - origin).
// The CPU computes originRel = float(origin - eye) in double, so the shader
// only ever adds small numbers. Never subtract two large floats here.
//
// Colour: the drawable is bgra8Unorm with an sRGB CAMetalLayer colourspace, so
// the shader outputs sRGB-encoded values directly (no linearisation). Ramps,
// palettes and file colours are sRGB values too.

#include <metal_stdlib>
using namespace metal;

// Must match ShaderTypes.hpp.
struct FrameUniforms {
  float4x4 projection;
  float4x4 viewRotation;
  float2 viewportSizePx;
  float pointSizePx;
  float pad;
};

struct CloudUniforms {
  float4 originRel;
  float4 solidColor;
  float heightLow;
  float heightInvRange;
  float intensityLow;
  float intensityInvRange;
  float brightness;
  uint colorMode;  // 0 Height, 1 Intensity, 2 RGB, 3 Label, 4 By Cloud
  uint pickIdBase;
  uint labelPalette;  // 0 categorical, 1 ASPRS
};

struct OverlayLine {
  float2 p0;
  float2 p1;
  float4 color;
  float widthPx;
  float pad0;
  float pad1;
  float pad2;
};

struct BackgroundUniforms {
  float4 top;
  float4 bottom;
  float heightPx;
  float widthPx;
  float radialStrength;
  float pad;
};

// Palette buffer layout (ShaderTypes.hpp): height ramp, intensity ramp,
// categorical palette, ASPRS palette.
constant uint kHeightOffset = 0;
constant uint kIntensityOffset = 256;
constant uint kCategoricalOffset = 512;
constant uint kCategoricalSize = 64;
constant uint kAsprsOffset = 576;

struct PointOut {
  float4 position [[position]];
  float pointSize [[point_size]];
  float4 color;
};

struct PickOut {
  float4 position [[position]];
  float pointSize [[point_size]];
  uint id [[flat]];
};

// Fast math does not keep NaN checks: test the bits. NaN and +-Inf become 0.
static float finiteOrZero(float x) {
  return (as_type<uint>(x) & 0x7f800000u) == 0x7f800000u ? 0.0f : x;
}

static float3 rampColor(constant uchar4* palette, uint offset, float t) {
  const float x = saturate(finiteOrZero(t)) * 255.0f;
  const uint i = min(uint(x), 254u);
  const float f = x - float(i);
  return mix(float3(palette[offset + i].rgb), float3(palette[offset + i + 1].rgb), f) / 255.0f;
}

static float4 clipPosition(float3 local, constant FrameUniforms& frame, constant CloudUniforms& cloud) {
  const float3 rel = local + cloud.originRel.xyz;
  const float3 view = (frame.viewRotation * float4(rel, 0.0f)).xyz;
  return frame.projection * float4(view, 1.0f);
}

vertex PointOut pointVertex(uint vid [[vertex_id]],
                            const device packed_float3* positions [[buffer(0)]],
                            constant FrameUniforms& frame [[buffer(1)]],
                            constant CloudUniforms& cloud [[buffer(2)]],
                            const device float* intensity [[buffer(3)]],
                            const device uchar4* rgba [[buffer(4)]],
                            const device uint* labels [[buffer(5)]],
                            constant uchar4* palette [[buffer(6)]]) {
  const float3 local = float3(positions[vid]);
  PointOut out;
  out.position = clipPosition(local, frame, cloud);
  out.pointSize = frame.pointSizePx;

  float3 color;
  switch (cloud.colorMode) {
    case 0:
      color = rampColor(palette, kHeightOffset, (local.z - cloud.heightLow) * cloud.heightInvRange);
      break;
    case 1:
      color = rampColor(palette, kIntensityOffset, (intensity[vid] - cloud.intensityLow) * cloud.intensityInvRange);
      break;
    case 2:
      color = float3(rgba[vid].rgb) / 255.0f;
      break;
    case 3: {
      const uint v = labels[vid];
      const uint entry = (cloud.labelPalette == 1u && v < 256u) ? kAsprsOffset + v : kCategoricalOffset + v % kCategoricalSize;
      color = float3(palette[entry].rgb) / 255.0f;
      break;
    }
    default:
      color = cloud.solidColor.rgb;
      break;
  }
  out.color = float4(color * cloud.brightness, 1.0f);
  return out;
}

// Small points are square: discard defeats hidden-surface removal on Apple
// GPUs, so only large points are cut round (SPEC 8.6).
fragment float4 pointFragment(PointOut in [[stage_in]]) {
  return in.color;
}

fragment float4 pointFragmentRound(PointOut in [[stage_in]], float2 coord [[point_coord]]) {
  const float2 d = coord - 0.5f;
  if (dot(d, d) > 0.25f) discard_fragment();
  return in.color;
}

// ---- Pick pass (SPEC 7.3): global ids, same transform, size and cut as the frame ----

vertex PickOut pickVertex(uint vid [[vertex_id]],
                          const device packed_float3* positions [[buffer(0)]],
                          constant FrameUniforms& frame [[buffer(1)]],
                          constant CloudUniforms& cloud [[buffer(2)]]) {
  PickOut out;
  out.position = clipPosition(float3(positions[vid]), frame, cloud);
  out.pointSize = frame.pointSizePx;
  out.id = cloud.pickIdBase + vid;
  return out;
}

fragment uint pickFragment(PickOut in [[stage_in]]) {
  return in.id;
}

fragment uint pickFragmentRound(PickOut in [[stage_in]], float2 coord [[point_coord]]) {
  const float2 d = coord - 0.5f;
  if (dot(d, d) > 0.25f) discard_fragment();
  return in.id;
}

// ---- Background: a vertical gradient (SPEC 8.6) ---------------------------------------

struct BackgroundOut {
  float4 position [[position]];
};

vertex BackgroundOut backgroundVertex(uint vid [[vertex_id]]) {
  // One triangle covering the viewport.
  const float2 p = float2(float((vid << 1) & 2u), float(vid & 2u));
  BackgroundOut out;
  out.position = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
  return out;
}

fragment float4 backgroundFragment(BackgroundOut in [[stage_in]], constant BackgroundUniforms& bg [[buffer(0)]]) {
  const float t = saturate(in.position.y / max(bg.heightPx, 1.0f));  // pixels from the top
  float4 color = mix(bg.top, bg.bottom, t);
  if (bg.radialStrength > 0.0f) {
    const float2 uv = float2(in.position.x / max(bg.widthPx, 1.0f), t) - 0.5f;
    const float r2 = dot(uv, uv) * 4.0f;  // 0 at centre, 1 at edge midpoints, 2 at corners
    const float shade = 1.0f + bg.radialStrength * (0.45f - r2 * 0.55f);
    color.rgb = saturate(color.rgb * shade);
  }
  return color;
}

// ---- Eye-Dome Lighting: shade point pixels from the frame's depth ------------------------

struct EdlUniforms {
  float2 viewMin;
  float2 viewMax;
  float radiusPx;
  float strength;
  float backgroundStep;
  float slopeThreshold;
};

// Drawn over the finished points with straight-alpha blending: black with
// alpha 1 - shade multiplies the pixel by shade. Reverse-Z stores near / distance,
// so log2(d_neighbour) - log2(d_centre) is how much nearer the neighbour is
// in log2 of the distance (positive: the pixel lies behind an edge).
fragment float4 edlFragment(BackgroundOut in [[stage_in]], depth2d<float, access::read> depth [[texture(0)]],
                            constant EdlUniforms& u [[buffer(0)]]) {
  const float centre = depth.read(uint2(in.position.xy));
  if (centre <= 0.0f) return float4(0.0f);  // the background stays as it is
  const float logCentre = log2(centre);
  const float diagonal = 0.70710678f;
  const float2 directions[8] = {float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1),
                                float2(diagonal, diagonal), float2(-diagonal, diagonal),
                                float2(diagonal, -diagonal), float2(-diagonal, -diagonal)};
  float sum = 0.0f;
  for (uint i = 0; i < 8; ++i) {
    const float2 q = in.position.xy + directions[i] * u.radiusPx;
    // Outside the viewport (a panel, the window edge) is not an edge.
    if (any(q < u.viewMin) || any(q >= u.viewMax)) continue;
    const float neighbour = depth.read(uint2(q));
    sum += neighbour > 0.0f ? max(0.0f, log2(neighbour) - logCentre - u.slopeThreshold) : u.backgroundStep;
  }
  const float shade = exp(-u.strength * sum / 8.0f);
  return float4(0.0f, 0.0f, 0.0f, 1.0f - shade);
}

// ---- Overlay lines: pivot marker and axis gizmo, in screen space ------------------------

struct OverlayOut {
  float4 position [[position]];
  float4 color;
  float2 local;     // distance along and across the segment, pixels
  float lengthPx;
  float halfWidth;
};

vertex OverlayOut overlayVertex(uint vid [[vertex_id]], uint iid [[instance_id]],
                                const device OverlayLine* lines [[buffer(0)]],
                                constant FrameUniforms& frame [[buffer(1)]]) {
  const OverlayLine line = lines[iid];
  float2 along = line.p1 - line.p0;
  const float len = length(along);
  along = len > 1e-4f ? along / len : float2(1.0f, 0.0f);
  const float2 normal = float2(-along.y, along.x);
  const float halfWidth = line.widthPx * 0.5f;
  const float extent = halfWidth + 1.0f;  // one more pixel for the anti-aliased edge
  // Two triangles: (0, 1, 2) and (0, 2, 3) over the quad 0-1-2-3.
  const uint corners[6] = {0u, 1u, 2u, 0u, 2u, 3u};
  const uint c = corners[vid];
  const float side = (c == 1u || c == 2u) ? 1.0f : -1.0f;
  OverlayOut out;
  out.local = float2(c >= 2u ? len + extent : -extent, side * extent);
  out.lengthPx = len;
  const float2 p = line.p0 + along * out.local.x + normal * out.local.y;
  out.position = float4(p.x / frame.viewportSizePx.x * 2.0f - 1.0f, 1.0f - p.y / frame.viewportSizePx.y * 2.0f, 0.0f, 1.0f);
  out.color = line.color;
  out.halfWidth = halfWidth;
  return out;
}

fragment float4 overlayFragment(OverlayOut in [[stage_in]]) {
  // Round caps also turn zero-length segments into anti-aliased dots.
  const float2 nearest = float2(clamp(in.local.x, 0.0f, in.lengthPx), 0.0f);
  const float coverage = saturate(in.halfWidth + 0.5f - distance(in.local, nearest));
  return float4(in.color.rgb, in.color.a * coverage);
}
