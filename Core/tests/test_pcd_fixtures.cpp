// Fixtures written by PCL 1.15.1 and Open3D 0.19.0 (tests/fixtures/README.md):
// the independent check that the reader understands the format the way
// other implementations write it.

#include <catch_amalgamated.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "data/Dataset.hpp"
#include "io/CloudDecoder.hpp"
#include "pointloom/data/Stats.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::io;
using namespace pointloom::test;

namespace {

const char* const kFormats[] = {"ascii", "binary", "binary_compressed"};

std::filesystem::path fixture(const std::string& dir, const std::string& name, const char* format) {
  return std::filesystem::path(POINTLOOM_FIXTURES_DIR) / dir / (name + "_" + format + ".pcd");
}

int fieldIndex(const PcdHeader& h, const std::string& name) {
  for (size_t i = 0; i < h.fields.size(); ++i) {
    if (h.fields[i].name == name) return static_cast<int>(i);
  }
  return -1;
}

struct Expect {
  uint64_t points = 40;
  Vec3d base{0.0, 0.0, 0.0};
  bool invalid = false;
  ColorSource color = ColorSource::None;
  bool intensity = false;
  bool label = false;
};

/// Decodes and checks every display point against the reference formulas.
DecodeResult checkFixture(const std::filesystem::path& path, const Expect& expect, PcdHeader& header) {
  DisplayBuffers buffers;
  DecodeResult r = decodeFile(path, buffers, {}, &header);
  REQUIRE(r.ok());
  CHECK(header.pointCount == expect.points);
  CHECK(header.colorSource == expect.color);
  CHECK(header.hasIntensity() == expect.intensity);
  CHECK(header.hasLabel() == expect.label);

  ReferenceCloud ref;
  ref.base = expect.base;
  ref.invalidPoints = expect.invalid;
  uint64_t valid = 0;
  for (uint64_t i = 0; i < expect.points; ++i) valid += ref.valid(i) ? 1 : 0;
  CHECK(r.stats.validPointCount == valid);
  CHECK(r.stats.loadedPointCount == valid);

  uint64_t mismatches = 0;
  for (uint64_t d = 0; d < r.stats.loadedPointCount; ++d) {
    const uint64_t i = r.indexMap.sourceRecord(d);
    REQUIRE(ref.valid(i));
    const Vec3d e = ref.xyz(i);
    const PackedPosition& p = buffers.positions[d];
    if (r.stats.origin.x + p.x != e.x || r.stats.origin.y + p.y != e.y || r.stats.origin.z + p.z != e.z) ++mismatches;
    if (expect.intensity && buffers.intensity[d] != static_cast<float>(refIntensity(i))) ++mismatches;
    if (expect.label && buffers.label[d] != refLabel(i)) ++mismatches;
    if (expect.color != ColorSource::None) {
      const Rgba8 c = buffers.rgba[d];
      const uint8_t alpha = expect.color == ColorSource::Rgba ? static_cast<uint8_t>(refAlpha(i)) : 255;
      if (c.r != refRed(i) || c.g != refGreen(i) || c.b != refBlue(i) || c.a != alpha) ++mismatches;
    }
  }
  CHECK(mismatches == 0);
  return r;
}

std::vector<double> readField(const std::filesystem::path& path, const PcdHeader& header, const std::string& name,
                              uint32_t element) {
  const int index = fieldIndex(header, name);
  REQUIRE(index >= 0);
  const Dataset dataset(path, io::CloudHeader::fromPcd(header), 0.0);
  std::vector<double> values(dataset.sourcePointCount());
  REQUIRE(dataset.readFieldAsDouble(static_cast<size_t>(index), element, values.data()).ok());
  return values;
}

}  // namespace

TEST_CASE("PCL fixtures", "[pcd][fixtures]") {
  const Vec3d utm{500000.0, 3500000.0, 50.0};
  for (const char* format : kFormats) {
    CAPTURE(format);
    PcdHeader h;

    checkFixture(fixture("pcl", "xyz", format), {}, h);

    {
      Expect e;
      e.invalid = true;
      e.intensity = true;
      checkFixture(fixture("pcl", "xyzi_padded", format), e, h);
      // binary keeps PCL's "_" fields; compressed and ascii leave them out.
      CHECK(h.fields.size() == (std::string(format) == "binary" ? 6u : 4u));
      if (std::string(format) == "binary") {
        CHECK(h.recordBytes == 32);
        CHECK(h.fields[3].role == FieldRole::Padding);
        CHECK(h.fields[3].count == 4);
      }
    }
    {
      Expect e;
      e.color = ColorSource::Rgb;
      checkFixture(fixture("pcl", "xyzrgb_padded", format), e, h);
      // PCL writes the float rgb field as TYPE U in ASCII files.
      CHECK(h.fields[static_cast<size_t>(h.color)].typeChar == (std::string(format) == "ascii" ? 'U' : 'F'));
    }
    {
      Expect e;
      e.color = ColorSource::Rgba;
      e.label = true;
      checkFixture(fixture("pcl", "xyz_rgba_label", format), e, h);
    }
    {
      Expect e;
      e.intensity = true;
      const auto path = fixture("pcl", "normal_count3", format);
      checkFixture(path, e, h);
      const std::vector<double> nz = readField(path, h, "normal", 2);
      const std::vector<double> nx = readField(path, h, "normal", 0);
      const std::vector<double> curvature = readField(path, h, "curvature", 0);
      for (uint64_t i = 0; i < 40; ++i) {
        CHECK(nz[i] == 0.125 * static_cast<double>(i % 8));
        CHECK(nx[i] == 0.5);
        CHECK(curvature[i] == 0.0625 * static_cast<double>(i % 4));
      }
    }
    {
      Expect e;
      e.base = utm;
      e.invalid = true;
      e.intensity = true;
      const DecodeResult r = checkFixture(fixture("pcl", "xyz_f8_utm_organized", format), e, h);
      CHECK(h.width == 8);
      CHECK(h.height == 5);
      // VIEWPOINT is stored and not applied (the points match the formulas).
      CHECK(h.viewpoint[0] == 10.0);
      CHECK(h.viewpoint[2] == 30.0);
      CHECK(h.viewpoint[6] == 1.0);
      CHECK(r.stats.sourceQuantization == float64Spacing(utm.y));
      CHECK_FALSE(r.stats.coarseQuantization());
    }
    {
      Expect e;
      e.label = true;
      const auto path = fixture("pcl", "extra_fields", format);
      checkFixture(path, e, h);
      const std::vector<double> ts = readField(path, h, "timestamp", 0);
      const std::vector<double> cluster = readField(path, h, "cluster_id", 0);
      for (uint64_t i = 0; i < 40; ++i) {
        CHECK(ts[i] == 1700000000.0 + 0.5 * static_cast<double>(i));
        CHECK(cluster[i] == static_cast<double>(i % 5));
      }
    }
    {
      Expect e;
      e.color = ColorSource::SeparateRgb;
      checkFixture(fixture("pcl", "xyz_r_g_b", format), e, h);
    }
    {
      Expect e;
      e.points = 0;
      const DecodeResult r = checkFixture(fixture("pcl", "empty", format), e, h);
      CHECK(r.stats.sourceBounds.empty());
    }
  }
}

TEST_CASE("Open3D fixtures", "[pcd][fixtures]") {
  for (const char* format : kFormats) {
    CAPTURE(format);
    PcdHeader h;
    {
      Expect e;
      e.color = ColorSource::Rgb;
      const auto path = fixture("open3d", "legacy_xyz_rgb_normal", format);
      checkFixture(path, e, h);
      CHECK(h.fields[0].type == ScalarType::Float32);  // the legacy writer stores float32
      const std::vector<double> nz = readField(path, h, "normal_z", 0);
      for (uint64_t i = 0; i < 40; ++i) CHECK(nz[i] == 0.125 * static_cast<double>(i % 8));
    }
    {
      Expect e;
      e.invalid = true;
      checkFixture(fixture("open3d", "legacy_xyz_invalid", format), e, h);
    }
    {
      Expect e;
      e.base = {500000.0, 3500000.0, 50.0};
      e.invalid = true;
      e.intensity = true;
      e.label = true;
      e.color = ColorSource::Rgb;
      checkFixture(fixture("open3d", "tensor_f8_utm", format), e, h);
      CHECK(h.fields[0].type == ScalarType::Float64);
      CHECK(h.fields[static_cast<size_t>(h.label)].type == ScalarType::Int32);
    }
    {
      Expect e;
      e.intensity = true;
      const auto path = fixture("open3d", "tensor_f4_extra", format);
      checkFixture(path, e, h);
      CHECK(h.fields[static_cast<size_t>(h.intensity)].type == ScalarType::UInt16);
      const std::vector<double> ts = readField(path, h, "timestamp", 0);
      const std::vector<double> ring = readField(path, h, "ring", 0);
      for (uint64_t i = 0; i < 40; ++i) {
        double expected = 1700000000.0 + 0.5 * static_cast<double>(i);
        if (std::string(format) == "ascii") {  // Open3D prints 10 significant digits
          char text[32];
          std::snprintf(text, sizeof(text), "%.10g", expected);
          expected = std::strtod(text, nullptr);
        }
        CHECK(ts[i] == expected);
        CHECK(ring[i] == static_cast<double>(i % 32));
      }
    }
  }
}
