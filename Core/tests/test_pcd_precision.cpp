// Reading precision (SPEC 10 reading precision, ADR-002) and decode statistics.

#include <catch_amalgamated.hpp>

#include <cmath>
#include <limits>
#include <vector>

#include "data/SyntheticCloud.hpp"
#include "io/CloudDecoder.hpp"
#include "pointloom/data/Stats.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::io;
using namespace pointloom::test;

namespace {

PcdSpec xyzSpec(char type, uint32_t size, uint64_t points, PcdDataFormat format = PcdDataFormat::Binary) {
  PcdSpec spec;
  spec.format = format;
  spec.width = points;
  spec.fields = {{"x", type, size, 1}, {"y", type, size, 1}, {"z", type, size, 1}};
  return spec;
}

/// Writes `points(i)` (world coordinates) and decodes the file.
template <typename PointFn>
DecodeResult writeAndDecode(const std::filesystem::path& path, const PcdSpec& spec, PointFn points,
                            DisplayBuffers& buffers) {
  writePcd(path, spec, [&](uint64_t i, size_t f, uint32_t) {
    const Vec3d p = points(i);
    return f == 0 ? p.x : (f == 1 ? p.y : p.z);
  });
  return decodeFile(path, buffers);
}

}  // namespace

TEST_CASE("The same shape at 0, 1e6 and 1e7 gives the same local coordinates (F8)", "[pcd][precision]") {
  TempDir dir;
  SyntheticCloudSpec shape;
  shape.center = {0.0, 0.0, 0.0};
  shape.pointCount = 20000;
  const Vec3d bases[] = {{0.0, 0.0, 0.0}, {1.0e6, 1.0e6, 0.0}, {1.0e7, 1.0e7, 0.0}};

  std::vector<DisplayBuffers> buffers(3);
  std::vector<DecodeResult> results;
  for (int k = 0; k < 3; ++k) {
    const PcdSpec spec = xyzSpec('F', 8, shape.pointCount);
    results.push_back(writeAndDecode(dir.file("shape" + std::to_string(k) + ".pcd"), spec,
                                     [&](uint64_t i) { return syntheticPoint(shape, i) + bases[k]; }, buffers[k]));
    REQUIRE(results.back().ok());
  }
  const double maxLocal = results[0].stats.maxLocalMetres;
  REQUIRE(maxLocal < 1000.0);
  const double tolerance = float32Spacing(maxLocal) + 1e-8;
  for (int k = 1; k < 3; ++k) {
    CAPTURE(k);
    // The origins differ by the base (the median picks the same point).
    CHECK(std::fabs(results[k].stats.origin.x - results[0].stats.origin.x - bases[k].x) < 1e-6);
    CHECK(std::fabs(results[k].stats.maxLocalMetres - maxLocal) < 1e-6);
    double worst = 0.0;
    for (uint64_t d = 0; d < results[0].stats.loadedPointCount; ++d) {
      // Same file size -> same shuffle -> same display order.
      REQUIRE(results[k].indexMap.sourceRecord(d) == results[0].indexMap.sourceRecord(d));
      const PackedPosition& a = buffers[0].positions[d];
      const PackedPosition& b = buffers[static_cast<size_t>(k)].positions[d];
      worst = std::max({worst, std::fabs(double{a.x} - b.x), std::fabs(double{a.y} - b.y), std::fabs(double{a.z} - b.z)});
    }
    CHECK(worst <= tolerance);
    CHECK(results[k].stats.sourceQuantization < 1e-8);  // float64 spacing, ~2 nm at 1e7
  }
  CHECK(results[2].stats.sourceQuantization == float64Spacing(1.0e7 + 400.0));
}

TEST_CASE("Float32 sources at UTM scale report their quantization", "[pcd][precision]") {
  TempDir dir;
  SyntheticCloudSpec shape;  // centred at (500000, 3500000, 50)
  shape.pointCount = 5000;
  DisplayBuffers buffers;
  const DecodeResult r =
      writeAndDecode(dir.file("utm_f4.pcd"), xyzSpec('F', 4, shape.pointCount),
                     [&](uint64_t i) { return syntheticPoint(shape, i); }, buffers);
  REQUIRE(r.ok());
  CHECK(r.stats.sourceQuantization == 0.25);  // float32 spacing at 3.5e6
  CHECK(r.stats.coarseQuantization());
  CHECK_FALSE(r.stats.largeLocalMagnitude());
  // float32 - float32 is exact in double and small enough to stay exact in float.
  for (uint64_t d = 0; d < r.stats.loadedPointCount; d += 7) {
    const uint64_t rec = r.indexMap.sourceRecord(d);
    const Vec3d p = syntheticPoint(shape, rec);
    CHECK(r.stats.origin.y + buffers.positions[d].y == static_cast<double>(static_cast<float>(p.y)));
  }
}

TEST_CASE("Quantization of integer and mixed coordinate types", "[pcd][precision]") {
  TempDir dir;
  DisplayBuffers buffers;
  SECTION("integer coordinates count as one unit (metres are assumed)") {
    const DecodeResult r = writeAndDecode(dir.file("int.pcd"), xyzSpec('I', 4, 500),
                                          [](uint64_t i) {
                                            return Vec3d{static_cast<double>(i), -static_cast<double>(i), 3.0};
                                          },
                                          buffers);
    REQUIRE(r.ok());
    CHECK(r.stats.sourceQuantization == 1.0);
    CHECK(r.stats.coarseQuantization());
    CHECK(r.stats.sourceBounds.min.y == -499.0);
  }
  SECTION("the largest axis wins") {
    PcdSpec spec = xyzSpec('F', 8, 300);
    spec.fields[1] = {"y", 'F', 4, 1};
    spec.fields[2] = {"z", 'U', 2, 1};
    const DecodeResult r = writeAndDecode(dir.file("mixed.pcd"), spec,
                                          [](uint64_t i) {
                                            return Vec3d{1.0e6 + static_cast<double>(i), 1000.0, static_cast<double>(i)};
                                          },
                                          buffers);
    REQUIRE(r.ok());
    CHECK(r.stats.sourceQuantization == 1.0);  // the U2 z axis
  }
  SECTION("float32 y dominates float64 x") {
    PcdSpec spec = xyzSpec('F', 8, 300);
    spec.fields[1] = {"y", 'F', 4, 1};
    const DecodeResult r = writeAndDecode(dir.file("mixed2.pcd"), spec,
                                          [](uint64_t i) {
                                            return Vec3d{1.0e6 + static_cast<double>(i), 70000.0, 1.0};
                                          },
                                          buffers);
    REQUIRE(r.ok());
    CHECK(r.stats.sourceQuantization == float32Spacing(70000.0));
  }
}

TEST_CASE("The origin is the median of the first 65536 valid points", "[pcd][precision][origin]") {
  TempDir dir;
  SECTION("fewer valid points than that: every valid point is used") {
    ReferenceCloud ref;
    ref.invalidPoints = true;  // 30% of the records
    ref.base = {1000.0, -2000.0, 30.0};
    const PcdSpec spec = xyzSpec('F', 8, 1001);
    const auto path = dir.file("few.pcd");
    writePcd(path, spec, ref.valueFn(spec));
    DisplayBuffers buffers;
    const DecodeResult r = decodeFile(path, buffers);
    REQUIRE(r.ok());
    std::vector<double> valid;
    for (uint64_t i = 0; i < 1001; ++i) {
      if (!ref.valid(i)) continue;
      const Vec3d p = ref.xyz(i);
      valid.insert(valid.end(), {p.x, p.y, p.z});
    }
    const Vec3d expected = medianOrigin(valid.data(), valid.size() / 3);
    CHECK(r.stats.validPointCount == valid.size() / 3);
    CHECK(r.stats.origin.x == expected.x);
    CHECK(r.stats.origin.y == expected.y);
    CHECK(r.stats.origin.z == expected.z);
  }
  SECTION("more than that: only the first 65536 valid points, counted after the invalid ones") {
    // 5000 invalid records, then 65536 valid points whose x grows with their
    // index, then 20000 points 1000 km away.
    constexpr uint64_t kInvalid = 5000, kSample = 65536, kFar = 20000;
    const auto point = [](uint64_t i) -> Vec3d {
      if (i < kInvalid) return {std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0};
      if (i < kInvalid + kSample) {
        const uint64_t j = i - kInvalid;
        return {0.25 * static_cast<double>(j), 0.5 * static_cast<double>(j % 100), 1.0};
      }
      return {1.0e6 + static_cast<double>(i), 1.0e6, 500.0};
    };
    DisplayBuffers buffers;
    const DecodeResult r =
        writeAndDecode(dir.file("many.pcd"), xyzSpec('F', 8, kInvalid + kSample + kFar), point, buffers);
    REQUIRE(r.ok());
    std::vector<double> sample;
    for (uint64_t i = kInvalid; i < kInvalid + kSample; ++i) {
      const Vec3d p = point(i);
      sample.insert(sample.end(), {p.x, p.y, p.z});
    }
    const Vec3d expected = medianOrigin(sample.data(), kSample);
    CHECK(r.stats.origin.x == expected.x);
    CHECK(r.stats.origin.y == expected.y);
    CHECK(r.stats.origin.z == expected.z);
    // Counting records instead of valid points would give 0.25 * 30268.
    CHECK(r.stats.origin.x == 0.25 * 32768.0);
    CHECK(r.stats.validPointCount == kSample + kFar);
  }
}

TEST_CASE("Far-away points at the start of a file do not move the origin", "[pcd][precision]") {
  TempDir dir;
  SyntheticCloudSpec shape;
  shape.pointCount = 100000;
  DisplayBuffers buffers;
  const DecodeResult r = writeAndDecode(dir.file("flyers.pcd"), xyzSpec('F', 8, shape.pointCount),
                                        [&](uint64_t i) {
                                          Vec3d p = syntheticPoint(shape, i);
                                          if (i < 300) p.x += 100000.0;  // 0.3%, 100 km away
                                          return p;
                                        },
                                        buffers);
  REQUIRE(r.ok());
  Bounds3d body;
  for (uint64_t i = 300; i < shape.pointCount; ++i) body.extend(syntheticPoint(shape, i));
  CHECK(r.stats.origin.x >= body.min.x);
  CHECK(r.stats.origin.x <= body.max.x);
  // The robust bounds (0.5% / 99.5%) ignore the flyers; the source bounds include them.
  CHECK(r.stats.robustBounds.max.x <= body.max.x + 1.0);
  CHECK(r.stats.sourceBounds.max.x > body.max.x + 90000.0);
  CHECK(r.stats.maxLocalHorizontal > 90000.0);
  CHECK(r.stats.maxLocalMetres == r.stats.maxLocalHorizontal);  // PCD: no units, metres
  CHECK(r.stats.largeLocalMagnitude());
}

TEST_CASE("XY direction from the decoded display prefix", "[pcd][stats]") {
  TempDir dir;
  for (double degrees : {0.0, 45.0, 120.0}) {
    CAPTURE(degrees);
    SyntheticCloudSpec corridor;
    corridor.pointCount = 60000;
    corridor.corridorAngle = degToRad(degrees);
    DisplayBuffers buffers;
    const DecodeResult r = writeAndDecode(dir.file("dir.pcd"), xyzSpec('F', 8, corridor.pointCount),
                                          [&](uint64_t i) { return syntheticPoint(corridor, i); }, buffers);
    REQUIRE(r.ok());
    REQUIRE(r.stats.principalYaw.has_value());
    double diff = std::fabs(radToDeg(*r.stats.principalYaw) - degrees);
    diff = std::min(diff, 180.0 - diff);
    CHECK(diff < 2.0);
  }
  // An isotropic blob has no main direction.
  DisplayBuffers buffers;
  const DecodeResult r = writeAndDecode(dir.file("blob.pcd"), xyzSpec('F', 8, 40000),
                                        [](uint64_t i) {
                                          const double a = static_cast<double>(i) * 2.399963;  // golden angle
                                          const double rr = std::sqrt(static_cast<double>(i));
                                          return Vec3d{rr * std::cos(a), rr * std::sin(a), 0.0};
                                        },
                                        buffers);
  REQUIRE(r.ok());
  CHECK_FALSE(r.stats.principalYaw.has_value());
}

TEST_CASE("Intensity range uses the 2% / 98% quantiles", "[pcd][stats]") {
  TempDir dir;
  PcdSpec spec = xyzSpec('F', 4, 10000);
  spec.fields.push_back({"intensity", 'F', 4, 1});
  const auto path = dir.file("intensity.pcd");
  writePcd(path, spec, [](uint64_t i, size_t f, uint32_t) {
    if (f == 3) return i < 100 ? 1.0e6 : static_cast<double>(i % 100);  // 1% outliers
    return static_cast<double>(i % 50);
  });
  DisplayBuffers buffers;
  const DecodeResult r = decodeFile(path, buffers);
  REQUIRE(r.ok());
  REQUIRE(r.stats.intensityLo.has_value());
  CHECK(*r.stats.intensityLo <= 3.0);
  CHECK(*r.stats.intensityHi >= 96.0);
  CHECK(*r.stats.intensityHi <= 99.0);  // the outliers are above 98%
}
