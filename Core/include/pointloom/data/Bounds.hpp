#pragma once

#include <algorithm>
#include <limits>

#include "pointloom/math/Vec.hpp"

namespace pointloom {

/// Axis-aligned bounding box in world coordinates (double). Starts empty.
struct Bounds3d {
  Vec3d min{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
            std::numeric_limits<double>::infinity()};
  Vec3d max{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
            -std::numeric_limits<double>::infinity()};

  bool empty() const noexcept { return !(min.x <= max.x && min.y <= max.y && min.z <= max.z); }

  void extend(Vec3d p) noexcept {
    min = {std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
    max = {std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
  }

  void merge(const Bounds3d& other) noexcept {
    if (other.empty()) return;
    extend(other.min);
    extend(other.max);
  }

  Vec3d center() const noexcept { return (min + max) * 0.5; }
  Vec3d size() const noexcept { return empty() ? Vec3d{} : max - min; }
  double halfDiagonal() const noexcept { return empty() ? 0.0 : length(max - min) * 0.5; }

  static Bounds3d fromMinMax(Vec3d lo, Vec3d hi) noexcept {
    Bounds3d b;
    b.min = lo;
    b.max = hi;
    return b;
  }
};

}  // namespace pointloom
