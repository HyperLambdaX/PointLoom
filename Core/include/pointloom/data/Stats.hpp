#pragma once

// Statistics shared by readers and generators (SPEC 8.1, statistics, and ADR-002).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "pointloom/data/Bounds.hpp"

namespace pointloom {

/// Per-axis median of the finite points in `xyz` (interleaved x,y,z doubles).
/// Used as the cloud origin: it only has to fall inside the data, and a few
/// far-away outliers cannot drag it away. Returns {0,0,0} if no finite point.
Vec3d medianOrigin(const double* xyz, size_t pointCount);

/// Spacing between adjacent float32 values at magnitude |x|:
/// 2^(floor(log2|x|) - 23). Returns 0 for x == 0.
double float32Spacing(double magnitude) noexcept;

/// Spacing between adjacent float64 values at magnitude |x|:
/// 2^(floor(log2|x|) - 52). Returns 0 for x == 0.
double float64Spacing(double magnitude) noexcept;

struct ValueRange {
  double lo = 0.0;
  double hi = 0.0;
};

/// Lower/upper quantiles of the finite entries of `values` (reordered in
/// place). Empty when there is no finite value.
std::optional<ValueRange> quantileRange(std::vector<double>& values, double lowQuantile, double highQuantile);

/// Per-axis lower/upper quantiles over a sample (0.5% / 99.5% for robust bounds).
Bounds3d quantileBounds(const std::vector<Vec3d>& sample, double lowQuantile = 0.005,
                        double highQuantile = 0.995);

/// Main XY direction (radians in [0, pi)) from the 2x2 covariance of the XY
/// coordinates. Empty when the eigenvalue ratio is below `minRatio`.
std::optional<double> principalXYDirection(const std::vector<Vec3d>& sample, double minRatio = 1.5);

/// Picks at most `maxCount` indices out of [0, count) with a fixed seed, so the
/// sample (and every statistic derived from it) is deterministic.
std::vector<uint64_t> sampleIndices(uint64_t count, uint64_t maxCount, uint64_t seed);

}  // namespace pointloom
