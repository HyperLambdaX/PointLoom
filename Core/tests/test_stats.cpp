#include <catch_amalgamated.hpp>
#include <cmath>
#include <limits>
#include <vector>

#include "data/Random.hpp"
#include "pointloom/data/Stats.hpp"

using namespace pointloom;
using Catch::Approx;

namespace {

std::vector<Vec3d> corridor(double angleDeg, double length, double width, size_t n, uint64_t seed) {
  SplitMix64 rng(seed);
  const double a = degToRad(angleDeg);
  std::vector<Vec3d> pts;
  pts.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    const double u = rng.uniform(-length / 2, length / 2);
    const double v = rng.uniform(-width / 2, width / 2);
    pts.push_back({500000.0 + u * std::cos(a) - v * std::sin(a), 3500000.0 + u * std::sin(a) + v * std::cos(a),
                   rng.uniform(40, 60)});
  }
  return pts;
}

double axisDistance(double a, double b) {
  // Distance between two undirected axes, in radians.
  double d = std::fmod(std::fabs(a - b), kPi);
  return std::min(d, kPi - d);
}

}  // namespace

TEST_CASE("principal XY direction on synthetic corridors", "[stats]") {
  for (double angle : {0.0, 45.0, 120.0}) {
    const auto pts = corridor(angle, 400.0, 40.0, 20000, 7);
    const auto dir = principalXYDirection(pts);
    REQUIRE(dir.has_value());
    REQUIRE(*dir >= 0.0);
    REQUIRE(*dir < kPi);
    REQUIRE(axisDistance(*dir, degToRad(angle)) < degToRad(1.0));
  }
}

TEST_CASE("nearly isotropic clouds have no principal direction", "[stats]") {
  const auto pts = corridor(30.0, 100.0, 95.0, 20000, 11);
  REQUIRE_FALSE(principalXYDirection(pts).has_value());
}

TEST_CASE("median origin ignores far outliers and non-finite points", "[stats]") {
  std::vector<double> xyz;
  SplitMix64 rng(3);
  for (int i = 0; i < 1000; ++i) {
    xyz.insert(xyz.end(), {500000.0 + rng.uniform(-10, 10), 3500000.0 + rng.uniform(-10, 10), 50.0 + rng.uniform(-2, 2)});
  }
  // A few flyers at the start of the "file", plus NaN / Inf.
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  xyz.insert(xyz.begin(), {0.0, 0.0, 0.0, 9e6, 9e6, 9e3, nan, 1.0, 1.0, inf, 2.0, 2.0});
  const Vec3d o = medianOrigin(xyz.data(), xyz.size() / 3);
  REQUIRE(std::fabs(o.x - 500000.0) < 10.0);
  REQUIRE(std::fabs(o.y - 3500000.0) < 10.0);
  REQUIRE(std::fabs(o.z - 50.0) < 2.0);

  REQUIRE(medianOrigin(xyz.data(), 0).x == 0.0);
}

TEST_CASE("float32 spacing follows 2^(floor(log2|x|) - 23)", "[stats]") {
  REQUIRE(float32Spacing(0.0) == 0.0);
  REQUIRE(float32Spacing(1.0) == std::ldexp(1.0, -23));
  REQUIRE(float32Spacing(10000.0) == Approx(0.000976).epsilon(0.01));    // ~0.98 mm
  REQUIRE(float32Spacing(50000.0) == Approx(0.0039).epsilon(0.01));      // ~3.9 mm
  REQUIRE(float32Spacing(1e6) == Approx(0.0625));                        // 6.25 cm
  REQUIRE(float32Spacing(5e6) == Approx(0.5));                           // 50 cm
  REQUIRE(float32Spacing(-5e6) == Approx(0.5));
  // Matches the real float32 neighbour distance.
  const float x = 3500000.0f;
  REQUIRE(float32Spacing(x) == static_cast<double>(std::nextafter(x, 1e30f) - x));
}

TEST_CASE("quantile bounds trim flyers", "[stats]") {
  std::vector<Vec3d> pts;
  for (int i = 0; i < 1000; ++i) pts.push_back({static_cast<double>(i), 0.0, 0.0});
  pts.push_back({1e7, 0.0, 0.0});
  const Bounds3d b = quantileBounds(pts);
  REQUIRE(b.max.x < 1001.0);
  REQUIRE(b.min.x <= 5.0);
}

TEST_CASE("sample indices are deterministic, in range and capped", "[stats]") {
  const auto a = sampleIndices(10'000'000, 1000, 42);
  const auto b = sampleIndices(10'000'000, 1000, 42);
  REQUIRE(a.size() == 1000);
  REQUIRE(a == b);
  for (uint64_t idx : a) REQUIRE(idx < 10'000'000);
  REQUIRE(sampleIndices(10, 1000, 1).size() == 10);
  REQUIRE(sampleIndices(0, 1000, 1).empty());
}
