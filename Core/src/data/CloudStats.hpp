#pragma once

// Statistics of a display cloud (SPEC 8.1, statistics), shared by the decoder
// (every format) and the synthetic generator. All world coordinates are double.

#include <cstdint>
#include <optional>
#include <vector>

#include "pointloom/data/Bounds.hpp"

namespace pointloom {

/// Above this local magnitude (in metres, each axis converted with its unit)
/// the Inspector warns that the file itself spans a large area (float32
/// spacing ~3.9 mm at 50 km). Empirical, not a guarantee.
inline constexpr double kLargeLocalMagnitudeMetres = 50000.0;
/// Above this source quantization the Inspector, the HUD and the file list
/// show a hint (SPEC 8.1 item 7: strictly above 1 cm, with a relative
/// tolerance, so the common LAS scale 0.01 does not count).
inline constexpr double kCoarseQuantizationMetres = 0.01;
inline constexpr double kCoarseQuantizationTolerance = 1e-6;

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
  /// Spacing of the source coordinates in metres (sourceQuantizationMetres):
  /// PCD float32 / float64 spacing at the largest magnitude, 1 unit for
  /// integer coordinates; LAS the scale. Converted with the coordinate
  /// system's units when known; the largest of the three axes.
  double sourceQuantization = 0.0;
  /// Largest |local coordinate| over the loaded points in the file's units:
  /// x / y (horizontal) and z (vertical) apart, because their units can differ
  /// (SPEC 8.1, coordinate reference systems; geographic files have degrees and metres).
  double maxLocalHorizontal = 0.0;
  double maxLocalVertical = 0.0;
  /// The larger of the two in metres, converted like sourceQuantization; the
  /// 50 km check uses it.
  double maxLocalMetres = 0.0;
  uint64_t sourcePointCount = 0;  // records in the source
  uint64_t validPointCount = 0;   // records with finite x, y, z
  uint64_t loadedPointCount = 0;  // points in the display buffers
  uint64_t withheldPointCount = 0;  // LAS: valid points with the withheld flag (displayed anyway)
  /// Label values of the valid points with exact counts over every point
  /// (not a sample), ascending; empty without a label field.
  std::vector<LabelCount> labelCounts;
  /// Valid points whose label value was not tracked (too many distinct values).
  uint64_t untrackedLabelPoints = 0;

  bool coarseQuantization() const noexcept {
    return sourceQuantization > kCoarseQuantizationMetres * (1.0 + kCoarseQuantizationTolerance);
  }
  bool largeLocalMagnitude() const noexcept { return maxLocalMetres > kLargeLocalMagnitudeMetres; }
};

}  // namespace pointloom
