#include <catch_amalgamated.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

#include "data/SyntheticCloud.hpp"
#include "pointloom/data/Stats.hpp"

using namespace pointloom;
using Catch::Approx;

TEST_CASE("synthetic cloud is deterministic and uses a local origin", "[synthetic]") {
  SyntheticCloudSpec spec;
  spec.pointCount = 50000;
  std::vector<PackedPosition> a(spec.pointCount), b(spec.pointCount);
  const auto sa = generateSyntheticCloud(spec, a.data(), nullptr);
  const auto sb = generateSyntheticCloud(spec, b.data(), nullptr);
  REQUIRE(sa);
  REQUIRE(sb);
  for (size_t i = 0; i < a.size(); ++i) {
    REQUIRE(a[i].x == b[i].x);
    REQUIRE(a[i].z == b[i].z);
  }
  REQUIRE(sa->origin.x == sb->origin.x);

  // Origin lies inside the data; local magnitudes stay small.
  REQUIRE(sa->origin.x > sa->sourceBounds.min.x);
  REQUIRE(sa->origin.x < sa->sourceBounds.max.x);
  REQUIRE(sa->origin.y > sa->sourceBounds.min.y);
  REQUIRE(sa->origin.y < sa->sourceBounds.max.y);
  REQUIRE(sa->maxLocalMetres < 400.0f);
  REQUIRE(sa->maxLocalMetres == std::max(sa->maxLocalHorizontal, sa->maxLocalVertical));
  REQUIRE(float32Spacing(sa->maxLocalMetres) < 1e-4);  // well under a millimetre

  // Robust bounds sit inside the exact bounds.
  REQUIRE(sa->robustBounds.min.x >= sa->sourceBounds.min.x);
  REQUIRE(sa->robustBounds.max.z <= sa->sourceBounds.max.z);
}

TEST_CASE("local positions reconstruct world coordinates", "[synthetic]") {
  SyntheticCloudSpec spec;
  spec.pointCount = 5000;
  std::vector<PackedPosition> local(spec.pointCount);
  const auto stats = generateSyntheticCloud(spec, local.data(), nullptr);
  REQUIRE(stats);
  const double tolerance = float32Spacing(stats->maxLocalMetres);
  for (uint64_t i = 0; i < spec.pointCount; i += 37) {
    const Vec3d world = syntheticPoint(spec, i);
    const Vec3d rebuilt = stats->origin + Vec3d{local[i].x, local[i].y, local[i].z};
    REQUIRE(std::fabs(rebuilt.x - world.x) <= tolerance);
    REQUIRE(std::fabs(rebuilt.y - world.y) <= tolerance);
    REQUIRE(std::fabs(rebuilt.z - world.z) <= tolerance);
  }
}

TEST_CASE("synthetic corridor has the configured principal direction", "[synthetic]") {
  SyntheticCloudSpec spec;
  spec.pointCount = 40000;
  spec.corridorAngle = degToRad(30.0);
  std::vector<PackedPosition> local(spec.pointCount);
  const auto stats = generateSyntheticCloud(spec, local.data(), nullptr);
  REQUIRE(stats);
  REQUIRE(stats->principalYaw.has_value());
  REQUIRE(*stats->principalYaw == Approx(degToRad(30.0)).margin(degToRad(1.0)));
}

TEST_CASE("generation stops when cancelled", "[synthetic]") {
  SyntheticCloudSpec spec;
  spec.pointCount = 1'000'000;
  std::vector<PackedPosition> local(spec.pointCount);
  std::atomic<bool> cancel{true};
  REQUIRE_FALSE(generateSyntheticCloud(spec, local.data(), &cancel).has_value());
}
