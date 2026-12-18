#pragma once

// Immutable per-frame description of what to draw (SPEC 7.3 / 8.6).
// Backends draw exactly what the snapshot says and never read workspace state.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "pointloom/Facade.hpp"
#include "pointloom/backend/GpuAllocator.hpp"
#include "pointloom/data/PointLayout.hpp"
#include "pointloom/math/Vec.hpp"

namespace pointloom {

// GPU data layout (SPEC 7.4): see pointloom/data/PointLayout.hpp.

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

/// Points at most this many pixels across are drawn square; larger ones are
/// cut round in the fragment shader (SPEC 8.6: discard costs hidden-surface
/// removal on Apple GPUs, so small points avoid it).
inline constexpr float kRoundPointMinPx = 3.0f;

/// Eye-Dome Lighting (SPEC 8.6): a post pass over the frame's depth that
/// darkens each point pixel by how much nearer its neighbours are (in log2 of
/// the distance), so shapes read without colour cues. The background is left
/// alone; a neighbour on the background counts as `backgroundStep`, which
/// outlines the silhouettes.
struct EdlSettings {
  bool enabled = false;
  float radiusPx = 2.0f;          // distance of the 8 neighbours
  float strength = 240.0f;        // shade = exp(-strength * mean step)
  float backgroundStep = 0.003f;  // log2 step counted for a background neighbour
  float slopeThreshold = 0.003f;  // dead-zone in log2 depth so tilted flat ground stays unshaded
};
/// Neighbour distance in points; the core scales it by the backing scale.
inline constexpr float kEdlRadiusPt = 1.0f;

struct DrawCloud {
  AllocationId positions = 0;
  AllocationId intensity = 0;  // 0 when absent
  AllocationId rgba = 0;
  AllocationId label = 0;
  uint64_t pointCount = 0;  // points to draw this frame (prefix of the buffer)
  /// Points the pick pass draws: always every loaded point, whatever the
  /// point budget draws (SPEC 7.3).
  uint64_t pickPointCount = 0;
  /// float(cloud.originWorld - camera.eyeWorld), subtracted in double first.
  float originRel[3] = {0.0f, 0.0f, 0.0f};
  /// The mode this cloud is drawn with (each cloud resolves the preferred
  /// mode against its own attributes, SPEC 8.6).
  ColorMode colorMode = ColorMode::Height;
  /// Height ramp ends in this cloud's local z (z - origin.z). The range in
  /// world units is shared by every drawn cloud.
  float heightLowLocal = 0.0f;
  float heightHighLocal = 1.0f;
  /// Intensity ramp ends (raw values), shared by every drawn cloud.
  float intensityLow = 0.0f;
  float intensityHigh = 1.0f;
  Color8 solidColor;  // By Cloud
  LabelPalette labelPalette = LabelPalette::Categorical;  // Label: Categorical or Asprs, per cloud
  bool dimmed = false;
  uint32_t pickIdBase = 1;  // first global pick id; 0 means "no hit"
};

/// A line segment drawn over the scene in screen space (pivot marker, axis
/// gizmo). Pixels, origin at the top-left of the viewport (SPEC 7.4).
struct OverlayLine {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
  float widthPx = 1.0f;
  Color8 color;
  float alpha = 1.0f;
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
  float pointSizePx = 2.0f;
  bool roundPoints = false;  // pointSizePx > kRoundPointMinPx
  CanvasTheme theme = CanvasTheme::Dark;
  EdlSettings edl;
  std::vector<DrawCloud> clouds;
  bool interacting = false;
  /// Drawn last, in order, without depth testing.
  std::vector<OverlayLine> overlay;
  /// Pick passes to render with this frame (SPEC 7.3). Same transform, point
  /// size, round cut and depth rule as the frame itself.
  std::vector<PickRequest> picks;

  bool empty() const noexcept { return clouds.empty(); }
};

}  // namespace pointloom
