#pragma once

// Statistics of a display cloud (SPEC 8.1 "统计量"), shared by the PCD
// decoder and the synthetic generator. All world coordinates are double.

#include <cstdint>
#include <optional>
#include <vector>

#include "pointloom/data/Bounds.hpp"

namespace pointloom {

/// Above this local magnitude the Inspector warns that the file itself spans a
/// large area (float32 spacing ~3.9 mm at 50 km). Empirical, not a guarantee.
inline constexpr double kLargeLocalMagnitudeMetres = 50000.0;
/// From this source quantization on, the Inspector and HUD show a hint.
inline constexpr double kCoarseQuantizationMetres = 0.01;

/// Points carrying one label value (see LabelHistogram).
struct LabelCount {
  uint32_t value = 0;
  uint64_t points = 0;
};

struct CloudStats {
  Vec3d origin;             // world coordinates of local (0, 0, 0)
  Bounds3d sourceBounds;    // every source point with finite x, y, z
  Bounds3d loadedBounds;    // the points in the display buffers
  Bounds3d robustBounds;    // 0.5% / 99.5% per axis, on a sample (approximate)
  std::optional<double> principalYaw;  // XY main direction in [0, pi), if pronounced
  std::optional<double> intensityLo;   // 2% quantile of intensity, on a sample
  std::optional<double> intensityHi;   // 98% quantile
  /// Spacing of the source coordinates at their largest magnitude (metres,
  /// assuming the file is in metres): float32 / float64 spacing, 1 for
  /// integer coordinates; the largest of the three axes.
  double sourceQuantization = 0.0;
  /// Largest |local coordinate| over the loaded points.
  double maxLocalMagnitude = 0.0;
  uint64_t sourcePointCount = 0;  // records in the source
  uint64_t validPointCount = 0;   // records with finite x, y, z
  uint64_t loadedPointCount = 0;  // points in the display buffers
  /// Label values of the valid points with exact counts over every point
  /// (not a sample), ascending; empty without a label field.
  std::vector<LabelCount> labelCounts;
  /// Valid points whose label value was not tracked (too many distinct values).
  uint64_t untrackedLabelPoints = 0;

  bool coarseQuantization() const noexcept { return sourceQuantization >= kCoarseQuantizationMetres; }
  bool largeLocalMagnitude() const noexcept { return maxLocalMagnitude > kLargeLocalMagnitudeMetres; }
};

}  // namespace pointloom
