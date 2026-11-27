#pragma once

// Immutable per-frame description of what to draw (SPEC 7.3 / 8.6).
// Backends draw exactly what the snapshot says and never read workspace state.

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "pointloom/Facade.hpp"
#include "pointloom/backend/GpuAllocator.hpp"
#include "pointloom/math/Vec.hpp"

namespace pointloom {

// ---- GPU data layout (SPEC 7.4) -------------------------------------------
// Positions: 3 x float32 per point, tightly packed, 12-byte stride
// (read as packed_float3 in MSL). Intensity: float32. Colour: 4 x uint8 RGBA.
// Label: uint32. One buffer per attribute; absent attributes are not allocated.

struct PackedPosition {
  float x, y, z;
};
static_assert(sizeof(PackedPosition) == 12, "positions must have a 12-byte stride");
static_assert(alignof(PackedPosition) == 4);
static_assert(std::is_trivially_copyable_v<PackedPosition>);

struct Rgba8 {
  uint8_t r, g, b, a;
};
static_assert(sizeof(Rgba8) == 4, "colours are 4 x uint8 (R, G, B, A)");

using LabelValue = uint32_t;
using IntensityValue = float;
static_assert(sizeof(LabelValue) == 4 && sizeof(IntensityValue) == 4);

/// Column-major 4x4 float matrix: element (row r, column c) is m[c * 4 + r].
struct Mat4f {
  float m[16];
};
static_assert(sizeof(Mat4f) == 64);

/// Converts a row-major double matrix to the GPU's column-major float layout.
inline Mat4f toColumnMajor(const Mat4d& m) noexcept {
  Mat4f out{};
  for (int c = 0; c < 4; ++c) {
    for (int r = 0; r < 4; ++r) out.m[c * 4 + r] = static_cast<float>(m.m[r][c]);
  }
  return out;
}

/// Embeds a 3x3 rotation into a column-major 4x4 (w row/column = identity).
inline Mat4f toColumnMajor(const Mat3d& m) noexcept {
  Mat4d full;
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) full.m[r][c] = m.m[r][c];
  }
  return toColumnMajor(full);
}

// ---- Snapshot ---------------------------------------------------------------

struct DrawCloud {
  AllocationId positions = 0;
  AllocationId intensity = 0;  // 0 when absent
  AllocationId rgba = 0;
  AllocationId label = 0;
  uint64_t pointCount = 0;  // points to draw this frame (prefix of the buffer)
  /// float(cloud.originWorld - camera.eyeWorld), subtracted in double first.
  float originRel[3] = {0.0f, 0.0f, 0.0f};
  /// Height colour range in this cloud's local coordinates (z - origin.z).
  float heightLowLocal = 0.0f;
  float heightHighLocal = 1.0f;
  bool dimmed = false;
  uint32_t pickIdBase = 1;  // first global pick id; 0 means "no hit"
};

struct PickRequest {
  uint64_t pickRequestId = 0;
  uint64_t viewRequestId = 0;
  uint32_t xPx = 0;
  uint32_t yPx = 0;
  uint32_t windowPx = 15;  // N x N window around the target
};

struct RenderSceneSnapshot {
  uint64_t frameId = 0;
  uint32_t viewportWidthPx = 0;
  uint32_t viewportHeightPx = 0;
  float backingScale = 1.0f;
  /// World -> view rotation only (no translation); w row/column is identity.
  Mat4f viewRotation{};
  /// Reverse-Z, infinite far plane, depth range [0, 1].
  Mat4f projection{};
  ColorMode colorMode = ColorMode::Height;
  float pointSizePx = 2.0f;
  std::vector<DrawCloud> clouds;
  bool interacting = false;
  bool showPivot = false;
  float pivotRel[3] = {0.0f, 0.0f, 0.0f};
  std::vector<PickRequest> picks;

  bool empty() const noexcept { return clouds.empty(); }
};

}  // namespace pointloom
