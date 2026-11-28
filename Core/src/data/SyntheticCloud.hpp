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

/// ASPRS classes used by the synthetic scene.
inline constexpr uint32_t kSyntheticGround = 2;
inline constexpr uint32_t kSyntheticMediumVegetation = 4;
inline constexpr uint32_t kSyntheticHighVegetation = 5;
inline constexpr uint32_t kSyntheticConductor = 14;
inline constexpr uint32_t kSyntheticTower = 15;
inline constexpr uint32_t kSyntheticInsulator = 16;  // rare: the conductor ends at the towers

/// One point of the scene with its attributes.
struct SyntheticSample {
  Vec3d world;
  uint32_t label = 0;      // ASPRS class, see above
  float intensity = 0.0f;  // 0-255, by class plus noise
  Rgba8 color{0, 0, 0, 255};
};

/// Point `index` (deterministic, independent of other points).
SyntheticSample syntheticSample(const SyntheticCloudSpec& spec, uint64_t index) noexcept;

/// World position of point `index`.
Vec3d syntheticPoint(const SyntheticCloudSpec& spec, uint64_t index) noexcept;

/// Where generateSyntheticCloud writes; each buffer holds spec.pointCount
/// entries. Attribute pointers may be null.
struct SyntheticTarget {
  PackedPosition* positions = nullptr;
  IntensityValue* intensity = nullptr;
  Rgba8* rgba = nullptr;
  LabelValue* label = nullptr;
};

/// Writes the local positions (world - origin, as float32) and the requested
/// attributes. Polls `cancel` and returns std::nullopt if it was set.
std::optional<CloudStats> generateSyntheticCloud(const SyntheticCloudSpec& spec, const SyntheticTarget& target,
                                                 const std::atomic<bool>* cancel);

/// Positions only.
std::optional<CloudStats> generateSyntheticCloud(const SyntheticCloudSpec& spec, PackedPosition* out,
                                                 const std::atomic<bool>* cancel);

}  // namespace pointloom
