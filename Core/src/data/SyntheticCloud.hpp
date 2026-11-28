#pragma once

// Procedurally generated point cloud used before the PCD reader exists (M0) and
// by tests. It goes through the same coordinate chain as a real file
// (ADR-002): world coordinates in double, origin = per-axis median of the
// first block, local float32 positions = world - origin.

#include <atomic>
#include <cstdint>
#include <optional>

#include "data/CloudStats.hpp"
#include "pointloom/data/PointLayout.hpp"
#include "pointloom/math/Vec.hpp"

namespace pointloom {

struct SyntheticCloudSpec {
  uint64_t pointCount = 100000;
  Vec3d center{500000.0, 3500000.0, 50.0};  // UTM-scale by default
  double corridorAngle = degToRad(30.0);   // XY direction of the corridor
  double length = 600.0;                   // metres along the corridor
  double width = 60.0;                     // metres across
  uint64_t seed = 0x506F696E746C6F6Full;
};

/// World position of point `index` (deterministic, independent of other points).
Vec3d syntheticPoint(const SyntheticCloudSpec& spec, uint64_t index) noexcept;

/// Writes `spec.pointCount` local positions (world - origin, as float32) into
/// `out`, which must hold at least that many entries. Polls `cancel` and
/// returns std::nullopt if it was set.
std::optional<CloudStats> generateSyntheticCloud(const SyntheticCloudSpec& spec, PackedPosition* out,
                                                 const std::atomic<bool>* cancel);

}  // namespace pointloom
