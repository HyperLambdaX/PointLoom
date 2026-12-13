// LAS files written by an independent implementation (laspy 2.7.0 with pyproj
// 3.8.0, tests/fixtures/las/, see tests/fixtures/README.md): every point
// against the formulas, the header facts and the coordinate systems as laspy
// wrote them. Guards against sharing a misreading with our own test writer.

#include <catch_amalgamated.hpp>

#include <filesystem>
#include <string>

#include "io/CloudDecoder.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::io;
using namespace pointloom::test;

namespace {

struct Expect {
  const char* file;
  uint8_t minor;
  uint8_t pointFormat;
  CrsSource crs;
  uint32_t epsg;
  UnitKind horizontal;
  UnitKind vertical;
  bool rgb8;
};

bool hasRgb(uint8_t pf) { return pf == 2 || pf == 3 || pf == 5 || pf == 7 || pf == 8 || pf == 10; }

}  // namespace

TEST_CASE("laspy fixtures decode to the reference values", "[las][fixtures]") {
  // laspy writes GeoTIFF keys for LAS < 1.4 without a linear unit key, so the
  // unit stays unspecified there (an EPSG code alone is not resolved, SPEC 8.1).
  const Expect expectations[] = {
      {"pf0_v12.las", 2, 0, CrsSource::None, 0, UnitKind::Unspecified, UnitKind::Unspecified, false},
      {"pf1_v12_utm.las", 2, 1, CrsSource::GeoTiff, 32650, UnitKind::Unspecified, UnitKind::Unspecified, false},
      {"pf2_v12_rgb8.las", 2, 2, CrsSource::None, 0, UnitKind::Unspecified, UnitKind::Unspecified, true},
      {"pf3_v12_rgb16_ftus.las", 2, 3, CrsSource::GeoTiff, 2227, UnitKind::Unspecified, UnitKind::Unspecified, false},
      {"pf4_v13.las", 3, 4, CrsSource::None, 0, UnitKind::Unspecified, UnitKind::Unspecified, false},
      {"pf5_v13_utm.las", 3, 5, CrsSource::GeoTiff, 32650, UnitKind::Unspecified, UnitKind::Unspecified, false},
      {"pf6_v14_utm.las", 4, 6, CrsSource::Wkt, 32650, UnitKind::Metre, UnitKind::Metre, false},
      {"pf7_v14_ftus.las", 4, 7, CrsSource::Wkt, 2227, UnitKind::UsSurveyFoot, UnitKind::UsSurveyFoot, false},
      {"pf8_v14_geographic.las", 4, 8, CrsSource::Wkt, 4326, UnitKind::Degree, UnitKind::Metre, false},
      {"pf9_v14.las", 4, 9, CrsSource::None, 0, UnitKind::Unspecified, UnitKind::Unspecified, false},
      {"pf10_v14_compound.las", 4, 10, CrsSource::Wkt, 6339, UnitKind::Metre, UnitKind::UsSurveyFoot, false},
      {"pf6_v14_extra.las", 4, 6, CrsSource::None, 0, UnitKind::Unspecified, UnitKind::Unspecified, false},
  };
  const std::filesystem::path dir = std::filesystem::path(POINTLOOM_FIXTURES_DIR) / "las";
  for (const Expect& e : expectations) {
    CAPTURE(e.file);
    const auto path = dir / e.file;
    CloudHeader h;
    REQUIRE(readCloudHeader(path, h).ok());
    REQUIRE(h.las != nullptr);
    CHECK(h.las->versionMinor == e.minor);
    CHECK(h.las->pointFormat == e.pointFormat);
    CHECK_FALSE(h.compressed());
    CHECK(h.warnings().empty());
    CHECK(h.pointCount() == 40);
    CHECK(h.crs.source == e.crs);
    CHECK(h.crs.epsg == e.epsg);
    CHECK(h.crs.horizontal.kind == e.horizontal);
    CHECK(h.crs.vertical.kind == e.vertical);
    CHECK(h.crs.geographic == (e.epsg == 4326));

    DisplayBuffers buffers;
    const DecodeResult r = decodeCloud(path, h, buffers.target(planDecode(h)), {}, nullptr);
    REQUIRE(r.ok());
    REQUIRE(r.stats.loadedPointCount == 40);
    CHECK(r.stats.withheldPointCount == 10);
    const bool geographic = e.epsg == 4326;
    const Vec3d scale = geographic ? Vec3d{1e-7, 1e-7, 0.01} : Vec3d{0.01, 0.01, 0.01};
    const Vec3d offset = geographic ? Vec3d{117.0, 31.0, 0.0} : Vec3d{500000.0, 3500000.0, 50.0};
    for (uint64_t k = 0; k < 40; ++k) {
      const uint64_t i = r.indexMap.sourceRecord(k);
      const double wx = static_cast<double>((i % 64) * 25) * scale.x + offset.x;
      const double wy = static_cast<double>(((i / 64) % 64) * 50) * scale.y + offset.y;
      const double wz = (static_cast<double>(i % 16) * 12.0 - 100.0) * scale.z + offset.z;
      REQUIRE(buffers.positions[k].x == static_cast<float>(wx - r.stats.origin.x));
      REQUIRE(buffers.positions[k].y == static_cast<float>(wy - r.stats.origin.y));
      REQUIRE(buffers.positions[k].z == static_cast<float>(wz - r.stats.origin.z));
      REQUIRE(buffers.intensity[k] == static_cast<float>((977 * i) % 65536));
      REQUIRE(buffers.label[k] == (e.pointFormat < 6 ? i % 32 : (11 * i) % 256));
      if (hasRgb(e.pointFormat)) {
        const Rgba8 c = buffers.rgba[k];
        if (e.rgb8) {
          REQUIRE(c.r == refRed(i));
          REQUIRE(c.g == refGreen(i));
          REQUIRE(c.b == refBlue(i));
        } else {
          REQUIRE(c.r == ((997 * i + 300) % 65536) >> 8);
          REQUIRE(c.g == ((6151 * i + 7) % 65536) >> 8);
          REQUIRE(c.b == ((389 * i + 4096) % 65536) >> 8);
        }
      }
    }
  }
}

TEST_CASE("laspy fixtures: extra bytes are named from the Extra Bytes VLR", "[las][fixtures]") {
  const auto path = std::filesystem::path(POINTLOOM_FIXTURES_DIR) / "las" / "pf6_v14_extra.las";
  CloudHeader h;
  REQUIRE(readCloudHeader(path, h).ok());
  const std::vector<FieldDescription> fields = h.fieldDescriptions();
  REQUIRE(fields.size() >= 2);
  CHECK(fields[fields.size() - 2].name == "height above ground");
  CHECK(fields[fields.size() - 2].typeChar == 'U');
  CHECK(fields[fields.size() - 2].size == 2);
  CHECK(fields.back().name == "range");
  CHECK(fields.back().typeChar == 'F');
  CHECK(fields.back().size == 8);
}
