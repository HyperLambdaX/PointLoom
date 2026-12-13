#include "data/SyntheticCloud.hpp"

#include <algorithm>
#include <array>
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

SyntheticSample syntheticSample(const SyntheticCloudSpec& spec, uint64_t index) noexcept {
  SplitMix64 rng(SplitMix64::hash(spec.seed ^ (index * 0x9E3779B97F4A7C15ull)));
  SyntheticSample out;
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
    out.label = kSyntheticGround;
  } else if (bucket < 85) {  // vegetation blobs beside the corridor centre line
    const auto blob = static_cast<int>(rng.next() % 24);
    const double bu = -halfLength + (blob + 0.5) * spec.length / 24.0;
    const double bv = (blob % 2 == 0 ? 1.0 : -1.0) * halfWidth * 0.6;
    const double radius = 3.0 + (blob % 5);
    const double r = radius * std::sqrt(rng.nextDouble());
    const double a = rng.uniform(0.0, 2.0 * kPi);
    u = bu + r * std::cos(a);
    v = bv + r * std::sin(a);
    const double above = rng.uniform(0.5, 4.0 + radius * 1.5);
    h = terrain(u, v) + above;
    out.label = above < 2.0 ? kSyntheticMediumVegetation : kSyntheticHighVegetation;
  } else if (bucket < 90) {  // lattice towers
    const auto tower = static_cast<int>(rng.next() % kTowerCount);
    const double tu = -halfLength + (tower + 0.5) * towerSpacing;
    const double t = rng.nextDouble();
    const double halfSide = 2.0 * (1.0 - t) + 0.4;  // tapers towards the top
    const auto leg = static_cast<int>(rng.next() % 4);
    u = tu + ((leg & 1) ? halfSide : -halfSide);
    v = (leg & 2) ? halfSide : -halfSide;
    h = terrain(tu, 0.0) + t * kTowerHeight;
    out.label = kSyntheticTower;
  } else {  // three conductors hanging between neighbouring towers (parabolic sag)
    const auto span = static_cast<int>(rng.next() % (kTowerCount - 1));
    const auto conductor = static_cast<int>(rng.next() % 3);
    const double u0 = -halfLength + (span + 0.5) * towerSpacing;
    const double t = rng.nextDouble();
    u = u0 + t * towerSpacing;
    v = (conductor - 1) * 4.0;
    const double sag = 6.0 * 4.0 * t * (1.0 - t);
    h = terrain(u0, 0.0) + kTowerHeight - 1.0 - sag;
    out.label = t < 0.02 || t > 0.98 ? kSyntheticInsulator : kSyntheticConductor;
  }

  const double c = std::cos(spec.corridorAngle);
  const double s = std::sin(spec.corridorAngle);
  out.world = {spec.center.x + u * c - v * s, spec.center.y + u * s + v * c, spec.center.z + h};

  // Intensity and colour by class plus noise from an independent hash, so the
  // positions stay exactly what they always were.
  SplitMix64 noise(SplitMix64::hash(spec.seed ^ 0x41747472ull ^ (index * 0xD1B54A32D192ED03ull)));
  struct Look {
    double intensity, spread;
    uint8_t r, g, b;
  };
  Look look{40.0, 20.0, 150, 125, 90};  // ground
  switch (out.label) {
    case kSyntheticMediumVegetation: look = {70.0, 25.0, 96, 166, 72}; break;
    case kSyntheticHighVegetation: look = {80.0, 25.0, 52, 124, 56}; break;
    case kSyntheticTower: look = {140.0, 30.0, 172, 172, 178}; break;
    case kSyntheticConductor: look = {185.0, 30.0, 206, 194, 168}; break;
    case kSyntheticInsulator: look = {230.0, 20.0, 236, 236, 242}; break;
    default: break;
  }
  out.intensity = static_cast<float>(std::clamp(look.intensity + noise.uniform(-1.0, 1.0) * look.spread, 0.0, 255.0));
  auto channel = [&](uint8_t base) {
    return static_cast<uint8_t>(std::clamp(static_cast<double>(base) + noise.uniform(-14.0, 14.0), 0.0, 255.0));
  };
  out.color = Rgba8{channel(look.r), channel(look.g), channel(look.b), 255};
  return out;
}

Vec3d syntheticPoint(const SyntheticCloudSpec& spec, uint64_t index) noexcept {
  return syntheticSample(spec, index).world;
}

std::optional<CloudStats> generateSyntheticCloud(const SyntheticCloudSpec& spec, PackedPosition* out,
                                                 const std::atomic<bool>* cancel) {
  SyntheticTarget target;
  target.positions = out;
  return generateSyntheticCloud(spec, target, cancel);
}

std::optional<CloudStats> generateSyntheticCloud(const SyntheticCloudSpec& spec, const SyntheticTarget& target,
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

  // 2. Local float positions: subtract in double, then convert. Attributes and
  //    exact label counts over every point.
  double maxHorizontal = 0.0;
  double maxVertical = 0.0;
  std::array<uint64_t, 32> classPoints{};
  for (uint64_t i = 0; i < spec.pointCount; ++i) {
    if (i % kCancelPollInterval == 0 && cancelled()) return std::nullopt;
    const SyntheticSample sample = syntheticSample(spec, i);
    const Vec3d& p = sample.world;
    stats.sourceBounds.extend(p);
    const Vec3d local = p - stats.origin;
    maxHorizontal = std::max({maxHorizontal, std::fabs(local.x), std::fabs(local.y)});
    maxVertical = std::max(maxVertical, std::fabs(local.z));
    target.positions[i] = PackedPosition{static_cast<float>(local.x), static_cast<float>(local.y),
                                         static_cast<float>(local.z)};
    if (target.intensity != nullptr) target.intensity[i] = sample.intensity;
    if (target.rgba != nullptr) target.rgba[i] = sample.color;
    if (target.label != nullptr) {
      target.label[i] = sample.label;
      ++classPoints[sample.label % classPoints.size()];
    }
  }
  if (target.label != nullptr) {
    for (uint32_t v = 0; v < classPoints.size(); ++v) {
      if (classPoints[v] != 0) stats.labelCounts.push_back(LabelCount{v, classPoints[v]});
    }
  }
  stats.loadedBounds = stats.sourceBounds;
  stats.maxLocalHorizontal = maxHorizontal;
  stats.maxLocalVertical = maxVertical;
  stats.maxLocalMetres = std::max(maxHorizontal, maxVertical);  // generated in metres
  // Generated in double, like an F8 file.
  const Bounds3d& b = stats.sourceBounds;
  stats.sourceQuantization = float64Spacing(std::max({std::fabs(b.min.x), std::fabs(b.max.x), std::fabs(b.min.y),
                                                      std::fabs(b.max.y), std::fabs(b.min.z), std::fabs(b.max.z)}));

  // 3. Robust statistics on a fixed-size deterministic sample.
  if (cancelled()) return std::nullopt;
  const std::vector<uint64_t> indices = sampleIndices(spec.pointCount, kStatsSampleSize, spec.seed);
  std::vector<Vec3d> sample;
  std::vector<double> intensities;
  sample.reserve(indices.size());
  if (target.intensity != nullptr) intensities.reserve(indices.size());
  for (uint64_t idx : indices) {
    const SyntheticSample s = syntheticSample(spec, idx);
    sample.push_back(s.world);
    if (target.intensity != nullptr) intensities.push_back(s.intensity);
  }
  stats.robustBounds = quantileBounds(sample);
  stats.principalYaw = principalXYDirection(sample);
  if (const auto range = quantileRange(intensities, 0.02, 0.98)) {
    stats.intensityLo = range->lo;
    stats.intensityHi = range->hi;
  }
  return stats;
}

}  // namespace pointloom
