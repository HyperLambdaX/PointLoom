#include "data/SyntheticCloud.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "data/Random.hpp"
#include "pointloom/data/Stats.hpp"

namespace pointloom {
namespace {

// Same idea as a reader's first read block: the origin only needs the start of the data.
constexpr uint64_t kOriginBlockPoints = 65536;
constexpr uint64_t kStatsSampleSize = 1000000;
constexpr uint64_t kCancelPollInterval = 65536;

constexpr double kTowerHeight = 30.0;
constexpr int kTowerCount = 4;

}  // namespace

Vec3d syntheticPoint(const SyntheticCloudSpec& spec, uint64_t index) noexcept {
  SplitMix64 rng(SplitMix64::hash(spec.seed ^ (index * 0x9E3779B97F4A7C15ull)));
  const double halfLength = spec.length * 0.5;
  const double halfWidth = spec.width * 0.5;
  const double towerSpacing = spec.length / kTowerCount;

  // Corridor-local coordinates: u along, v across, h above the base height.
  double u = 0.0, v = 0.0, h = 0.0;
  const uint64_t bucket = index % 100;
  auto terrain = [&](double uu, double vv) {
    return 2.0 * std::sin(uu / 40.0) + 1.5 * std::cos(vv / 15.0);
  };

  if (bucket < 70) {  // ground
    u = rng.uniform(-halfLength, halfLength);
    v = rng.uniform(-halfWidth, halfWidth);
    h = terrain(u, v) + rng.uniform(-0.05, 0.05);
  } else if (bucket < 85) {  // vegetation blobs beside the corridor centre line
    const auto blob = static_cast<int>(rng.next() % 24);
    const double bu = -halfLength + (blob + 0.5) * spec.length / 24.0;
    const double bv = (blob % 2 == 0 ? 1.0 : -1.0) * halfWidth * 0.6;
    const double radius = 3.0 + (blob % 5);
    const double r = radius * std::sqrt(rng.nextDouble());
    const double a = rng.uniform(0.0, 2.0 * kPi);
    u = bu + r * std::cos(a);
    v = bv + r * std::sin(a);
    h = terrain(u, v) + rng.uniform(0.5, 4.0 + radius * 1.5);
  } else if (bucket < 90) {  // lattice towers
    const auto tower = static_cast<int>(rng.next() % kTowerCount);
    const double tu = -halfLength + (tower + 0.5) * towerSpacing;
    const double t = rng.nextDouble();
    const double halfSide = 2.0 * (1.0 - t) + 0.4;  // tapers towards the top
    const auto leg = static_cast<int>(rng.next() % 4);
    u = tu + ((leg & 1) ? halfSide : -halfSide);
    v = (leg & 2) ? halfSide : -halfSide;
    h = terrain(tu, 0.0) + t * kTowerHeight;
  } else {  // three conductors hanging between neighbouring towers (parabolic sag)
    const auto span = static_cast<int>(rng.next() % (kTowerCount - 1));
    const auto conductor = static_cast<int>(rng.next() % 3);
    const double u0 = -halfLength + (span + 0.5) * towerSpacing;
    const double t = rng.nextDouble();
    u = u0 + t * towerSpacing;
    v = (conductor - 1) * 4.0;
    const double sag = 6.0 * 4.0 * t * (1.0 - t);
    h = terrain(u0, 0.0) + kTowerHeight - 1.0 - sag;
  }

  const double c = std::cos(spec.corridorAngle);
  const double s = std::sin(spec.corridorAngle);
  return {spec.center.x + u * c - v * s, spec.center.y + u * s + v * c, spec.center.z + h};
}

std::optional<CloudStats> generateSyntheticCloud(const SyntheticCloudSpec& spec, PackedPosition* out,
                                                 const std::atomic<bool>* cancel) {
  auto cancelled = [cancel] { return cancel != nullptr && cancel->load(std::memory_order_relaxed); };

  CloudStats stats;
  stats.sourcePointCount = spec.pointCount;
  stats.validPointCount = spec.pointCount;
  stats.loadedPointCount = spec.pointCount;

  // 1. Origin from the first block (doubles, never a full double copy of the cloud).
  const uint64_t blockCount = std::min(spec.pointCount, kOriginBlockPoints);
  {
    std::vector<double> block(blockCount * 3);
    for (uint64_t i = 0; i < blockCount; ++i) {
      const Vec3d p = syntheticPoint(spec, i);
      block[3 * i] = p.x;
      block[3 * i + 1] = p.y;
      block[3 * i + 2] = p.z;
    }
    stats.origin = medianOrigin(block.data(), blockCount);
  }

  // 2. Local float positions: subtract in double, then convert.
  double maxLocal = 0.0;
  for (uint64_t i = 0; i < spec.pointCount; ++i) {
    if (i % kCancelPollInterval == 0 && cancelled()) return std::nullopt;
    const Vec3d p = syntheticPoint(spec, i);
    stats.sourceBounds.extend(p);
    const Vec3d local = p - stats.origin;
    maxLocal = std::max({maxLocal, std::fabs(local.x), std::fabs(local.y), std::fabs(local.z)});
    out[i] = PackedPosition{static_cast<float>(local.x), static_cast<float>(local.y),
                            static_cast<float>(local.z)};
  }
  stats.loadedBounds = stats.sourceBounds;
  stats.maxLocalMagnitude = maxLocal;
  // Generated in double, like an F8 file.
  const Bounds3d& b = stats.sourceBounds;
  stats.sourceQuantization = float64Spacing(std::max({std::fabs(b.min.x), std::fabs(b.max.x), std::fabs(b.min.y),
                                                      std::fabs(b.max.y), std::fabs(b.min.z), std::fabs(b.max.z)}));

  // 3. Robust statistics on a fixed-size deterministic sample.
  if (cancelled()) return std::nullopt;
  const std::vector<uint64_t> indices = sampleIndices(spec.pointCount, kStatsSampleSize, spec.seed);
  std::vector<Vec3d> sample;
  sample.reserve(indices.size());
  for (uint64_t idx : indices) sample.push_back(syntheticPoint(spec, idx));
  stats.robustBounds = quantileBounds(sample);
  stats.principalYaw = principalXYDirection(sample);
  return stats;
}

}  // namespace pointloom
