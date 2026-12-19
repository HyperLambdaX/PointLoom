// LAS reading (SPEC 8.1 LAS format details, SPEC 10): point formats 0-10 in every
// version that defines them, scale / offset, classification, 8 / 16-bit RGB,
// withheld points, extra bytes, header variants and errors, LAZ judged from
// the content, coordinate systems and units, precision, robustness.

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

#include "data/Dataset.hpp"
#include "data/Random.hpp"
#include "io/CloudDecoder.hpp"
#include "io/LasHeader.hpp"
#include "support/LasTestWriter.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::io;
using namespace pointloom::test;

namespace {

bool hasRgb(uint8_t pf) { return pf == 2 || pf == 3 || pf == 5 || pf == 7 || pf == 8 || pf == 10; }

/// Deterministic points; colours are 16-bit unless `eightBitColor`.
LasPoint refPoint(uint64_t i, bool eightBitColor = false) {
  LasPoint p;
  p.x = static_cast<int32_t>(i % 64) * 25 - 800;
  p.y = static_cast<int32_t>((i / 64) % 64) * 50 + 100;
  p.z = static_cast<int32_t>(i % 16) * 12 - 90;
  p.intensity = static_cast<uint16_t>((i * 977) % 65000);
  p.classification = static_cast<uint8_t>((i * 11) % 256);
  p.synthetic = i % 3 == 0;
  p.keyPoint = i % 5 == 0;
  p.withheld = i % 4 == 1;
  p.overlap = i % 6 == 2;
  p.gpsTime = 1.5 * static_cast<double>(i);
  if (eightBitColor) {
    p.red = static_cast<uint16_t>(refRed(i));
    p.green = static_cast<uint16_t>(refGreen(i));
    p.blue = static_cast<uint16_t>(refBlue(i));
  } else {
    p.red = static_cast<uint16_t>((i * 997 + 300) % 65536);
    p.green = static_cast<uint16_t>((i * 6151 + 7) % 65536);
    p.blue = static_cast<uint16_t>((i * 389 + 4096) % 65536);
  }
  return p;
}

uint32_t expectedLabel(const LasPoint& p, uint8_t pf) { return pf < 6 ? (p.classification & 0x1Fu) : p.classification; }

struct Decoded {
  CloudHeader header;
  DecodeResult result;
  DisplayBuffers buffers;
};

Decoded decodeLas(const std::filesystem::path& path, DecodeOptions options = {}) {
  Decoded d;
  d.result.error = readCloudHeader(path, d.header);
  if (!d.result.error.ok()) return d;
  const DecodeTarget target = d.buffers.target(planDecode(d.header, options.maxLoadedPoints));
  d.result = decodeCloud(path, d.header, target, options, nullptr);
  return d;
}

ReadError headerError(const std::filesystem::path& path) {
  CloudHeader h;
  return readCloudHeader(path, h);
}

/// Every display point against the source record it came from.
void checkPoints(const Decoded& d, const LasSpec& spec, const LasPointFn& point, bool eightBitColor) {
  const DecodeResult& r = d.result;
  const Vec3d origin = r.stats.origin;
  for (uint64_t k = 0; k < r.stats.loadedPointCount; ++k) {
    const uint64_t i = r.indexMap.sourceRecord(k);
    const LasPoint p = point(i);
    const double wx = p.x * spec.scale.x + spec.offset.x;
    const double wy = p.y * spec.scale.y + spec.offset.y;
    const double wz = p.z * spec.scale.z + spec.offset.z;
    REQUIRE(d.buffers.positions[k].x == static_cast<float>(wx - origin.x));
    REQUIRE(d.buffers.positions[k].y == static_cast<float>(wy - origin.y));
    REQUIRE(d.buffers.positions[k].z == static_cast<float>(wz - origin.z));
    REQUIRE(d.buffers.intensity[k] == static_cast<float>(p.intensity));
    REQUIRE(d.buffers.label[k] == expectedLabel(p, spec.pointFormat));
    if (hasRgb(spec.pointFormat)) {
      const int shift = eightBitColor ? 0 : 8;
      REQUIRE(d.buffers.rgba[k].r == static_cast<uint8_t>(p.red >> shift));
      REQUIRE(d.buffers.rgba[k].g == static_cast<uint8_t>(p.green >> shift));
      REQUIRE(d.buffers.rgba[k].b == static_cast<uint8_t>(p.blue >> shift));
      REQUIRE(d.buffers.rgba[k].a == 255);
    }
  }
}

struct VersionFormat {
  uint8_t minor;
  uint8_t pointFormat;
};

std::vector<VersionFormat> validCombinations() {
  std::vector<VersionFormat> out;
  for (uint8_t pf = 0; pf <= 3; ++pf) {
    for (uint8_t minor = 2; minor <= 4; ++minor) out.push_back({minor, pf});
  }
  for (uint8_t pf = 4; pf <= 5; ++pf) {
    for (uint8_t minor = 3; minor <= 4; ++minor) out.push_back({minor, pf});
  }
  for (uint8_t pf = 6; pf <= 10; ++pf) out.push_back({4, pf});
  return out;
}

bool hasWarning(const CloudHeader& h, HeaderWarningCode code) {
  for (const HeaderWarning& w : h.warnings()) {
    if (w.code == code) return true;
  }
  return false;
}

}  // namespace

TEST_CASE("LAS: every point format decodes in every version that defines it", "[las][decode]") {
  TempDir dir;
  for (const VersionFormat& vf : validCombinations()) {
    CAPTURE(vf.minor, vf.pointFormat);
    LasSpec spec;
    spec.versionMinor = vf.minor;
    spec.pointFormat = vf.pointFormat;
    spec.pointCount = 205;  // several blocks and a partial one
    spec.scale = {0.01, 0.02, 0.005};
    spec.offset = {500000.0, 3500000.0, 50.0};
    const LasPointFn point = [](uint64_t i) { return refPoint(i); };
    const auto path = dir.file("f.las");
    writeLas(path, spec, point);

    const Decoded d = decodeLas(path);
    REQUIRE(d.result.ok());
    const CloudHeader& h = d.header;
    REQUIRE(h.las != nullptr);
    CHECK(h.format == CloudFormat::Las);
    CHECK(h.las->versionMinor == vf.minor);
    CHECK(h.las->pointFormat == vf.pointFormat);
    CHECK(h.las->recordLength == spec.standardRecordLength());
    CHECK_FALSE(h.compressed());
    CHECK(h.warnings().empty());
    CHECK(h.pointCount() == 205);
    CHECK(h.hasIntensity());
    CHECK(h.hasLabel());
    CHECK(h.hasColor() == hasRgb(vf.pointFormat));
    CHECK(d.result.plan.rgba == hasRgb(vf.pointFormat));
    CHECK(d.result.stats.loadedPointCount == 205);
    checkPoints(d, spec, point, false);

    // Withheld points are shown and counted; the label legend counts every point.
    uint64_t withheld = 0;
    for (uint64_t i = 0; i < 205; ++i) withheld += refPoint(i).withheld ? 1 : 0;
    CHECK(d.result.stats.withheldPointCount == withheld);
    uint64_t counted = 0;
    for (const LabelCount& c : d.result.stats.labelCounts) {
      counted += c.points;
      if (vf.pointFormat < 6) CHECK(c.value < 32);
    }
    CHECK(counted == 205);

    // The Inspector's field list names the standard fields (bit fields too).
    const std::vector<FieldDescription> fields = h.fieldDescriptions();
    REQUIRE(fields.size() >= 10);
    CHECK(fields[0].name == "X");
    const bool hasBits = std::any_of(fields.begin(), fields.end(), [](const FieldDescription& f) { return f.bits > 0; });
    CHECK(hasBits);
    const bool listsRgb = std::any_of(fields.begin(), fields.end(), [](const FieldDescription& f) { return f.name == "red"; });
    CHECK(listsRgb == hasRgb(vf.pointFormat));
  }
}

TEST_CASE("LAS: a point format the version does not define is read with a warning", "[las][decode]") {
  TempDir dir;
  for (const VersionFormat& vf : {VersionFormat{2, 6}, VersionFormat{2, 4}, VersionFormat{3, 7}, VersionFormat{3, 10}}) {
    CAPTURE(vf.minor, vf.pointFormat);
    LasSpec spec;
    spec.versionMinor = vf.minor;
    spec.pointFormat = vf.pointFormat;
    spec.pointCount = 40;
    const LasPointFn point = [](uint64_t i) { return refPoint(i); };
    const auto path = dir.file("mismatch.las");
    writeLas(path, spec, point);
    const Decoded d = decodeLas(path);
    REQUIRE(d.result.ok());
    REQUIRE(d.header.warnings().size() == 1);
    CHECK(d.header.warnings()[0].code == HeaderWarningCode::PointFormatVersion);
    CHECK(d.header.warnings()[0].token == "1." + std::to_string(vf.minor) + "/" + std::to_string(vf.pointFormat));
    checkPoints(d, spec, point, false);
  }
}

TEST_CASE("LAS: scale and offset in double, read back exactly through the Dataset", "[las][decode][dataset]") {
  TempDir dir;
  const Vec3d scales[] = {{0.01, 0.01, 0.01}, {0.001, 0.001, 0.001}, {0.0025, 0.005, 0.0001}, {1.0, 1.0, 0.1}};
  const Vec3d offsets[] = {{0.0, 0.0, 0.0}, {500000.0, 3500000.0, 50.0}, {1e7, 1e7, 0.0}, {-1234567.5, -2e6, -100.0}};
  for (const Vec3d& scale : scales) {
    for (const Vec3d& offset : offsets) {
      CAPTURE(scale.x, scale.y, scale.z, offset.x, offset.y, offset.z);
      LasSpec spec;
      spec.pointFormat = 1;
      spec.pointCount = 150;
      spec.scale = scale;
      spec.offset = offset;
      const LasPointFn point = [](uint64_t i) { return refPoint(i); };
      const auto path = dir.file("so.las");
      writeLas(path, spec, point);
      const Decoded d = decodeLas(path);
      REQUIRE(d.result.ok());
      checkPoints(d, spec, point, false);
      CHECK(d.result.stats.sourceQuantization == Catch::Approx(std::max({scale.x, scale.y, scale.z})));

      // Display points map back to source records with full precision (SPEC 8.2).
      const Dataset dataset(path, d.header, d.result.stats.sourceQuantization);
      std::vector<uint64_t> records;
      for (uint64_t k = 0; k < d.result.stats.loadedPointCount; k += 7) records.push_back(d.result.indexMap.sourceRecord(k));
      std::sort(records.begin(), records.end());
      std::vector<Vec3d> world;
      REQUIRE(dataset.readPositions(records, world).ok());
      for (size_t n = 0; n < records.size(); ++n) {
        const LasPoint p = refPoint(records[n]);
        CHECK(world[n].x == p.x * scale.x + offset.x);
        CHECK(world[n].y == p.y * scale.y + offset.y);
        CHECK(world[n].z == p.z * scale.z + offset.z);
      }
      std::vector<double> xs(150);
      REQUIRE(dataset.readFieldAsDouble(static_cast<size_t>(d.header.layout.x), 0, xs.data()).ok());
      CHECK(xs[37] == refPoint(37).x * scale.x + offset.x);
    }
  }
}

TEST_CASE("LAS: RGB is 8-bit unless a channel exceeds 255 anywhere in the file", "[las][decode][color]") {
  TempDir dir;
  SECTION("8-bit values in the 16-bit fields are used as they are") {
    LasSpec spec;
    spec.pointFormat = 2;
    spec.pointCount = 300;
    const LasPointFn point = [](uint64_t i) { return refPoint(i, true); };
    writeLas(dir.file("c8.las"), spec, point);
    const Decoded d = decodeLas(dir.file("c8.las"));
    REQUIRE(d.result.ok());
    checkPoints(d, spec, point, true);
  }
  SECTION("16-bit values take the high byte") {
    LasSpec spec;
    spec.versionMinor = 4;
    spec.pointFormat = 7;
    spec.pointCount = 300;
    const LasPointFn point = [](uint64_t i) { return refPoint(i); };
    writeLas(dir.file("c16.las"), spec, point);
    const Decoded d = decodeLas(dir.file("c16.las"));
    REQUIRE(d.result.ok());
    checkPoints(d, spec, point, false);
  }
  SECTION("the first value above 255 late in the file clears what was written as 8-bit") {
    LasSpec spec;
    spec.pointFormat = 3;
    spec.pointCount = 3000;
    const LasPointFn point = [](uint64_t i) {
      LasPoint p = refPoint(i, true);
      if (i == 2900) p.blue = 4000;  // the only value above 255
      return p;
    };
    writeLas(dir.file("late.las"), spec, point);
    const Decoded d = decodeLas(dir.file("late.las"));
    REQUIRE(d.result.ok());
    checkPoints(d, spec, point, false);  // every colour as 16-bit: the 8-bit values become 0
  }
  SECTION("a value above 255 in a block that is not loaded still decides") {
    LasSpec spec;
    spec.pointFormat = 2;
    spec.pointCount = 3200;  // 100 blocks
    DecodeOptions subset;
    subset.maxLoadedPoints = 320;
    const auto path = dir.file("subset.las");
    writeLas(path, spec, [](uint64_t i) { return refPoint(i, true); });
    Decoded first = decodeLas(path, subset);
    REQUIRE(first.result.ok());
    REQUIRE(first.result.plan.subset);
    std::vector<bool> loaded(3200, false);
    for (uint64_t k = 0; k < first.result.stats.loadedPointCount; ++k) loaded[first.result.indexMap.sourceRecord(k)] = true;
    uint64_t hidden = 0;
    while (loaded[hidden]) ++hidden;
    // Same size (same shuffle seed), one value above 255 in a record that is not loaded.
    const LasPointFn point = [hidden](uint64_t i) {
      LasPoint p = refPoint(i, true);
      if (i == hidden) p.red = 300;
      return p;
    };
    writeLas(path, spec, point);
    bumpModificationTime(path);
    const Decoded d = decodeLas(path, subset);
    REQUIRE(d.result.ok());
    REQUIRE(d.result.stats.loadedPointCount == first.result.stats.loadedPointCount);
    checkPoints(d, spec, point, false);
  }
}

TEST_CASE("LAS: extra bytes, with and without the Extra Bytes VLR", "[las][header]") {
  TempDir dir;
  const LasPointFn point = [](uint64_t i) { return refPoint(i); };
  SECTION("described by the VLR") {
    LasSpec spec;
    spec.versionMinor = 4;
    spec.pointFormat = 6;
    spec.pointCount = 50;
    spec.extraBytes = 2 + 8 + 12 + 3;
    spec.vlrs.push_back(extraBytesRecord({{"height above ground", 3, 0}, {"range", 10, 0}, {"normal", 29, 0}, {"tag", 0, 3}}));
    writeLas(dir.file("eb.las"), spec, point);
    const Decoded d = decodeLas(dir.file("eb.las"));
    REQUIRE(d.result.ok());
    CHECK(d.header.warnings().empty());
    const std::vector<FieldDescription> fields = d.header.fieldDescriptions();
    REQUIRE(fields.size() >= 4);
    const FieldDescription* f = &fields[fields.size() - 4];
    CHECK(f[0].name == "height above ground");
    CHECK(f[0].typeChar == 'U');
    CHECK(f[0].size == 2);
    CHECK(f[1].name == "range");
    CHECK(f[1].typeChar == 'F');
    CHECK(f[1].size == 8);
    CHECK(f[2].name == "normal");
    CHECK(f[2].size == 4);
    CHECK(f[2].count == 3);
    CHECK(f[3].name == "tag");
    CHECK(f[3].count == 3);
    checkPoints(d, spec, point, false);
  }
  SECTION("without the VLR: one raw field") {
    LasSpec spec;
    spec.pointFormat = 1;
    spec.pointCount = 50;
    spec.extraBytes = 5;
    writeLas(dir.file("raw.las"), spec, point);
    const Decoded d = decodeLas(dir.file("raw.las"));
    REQUIRE(d.result.ok());
    const std::vector<FieldDescription> fields = d.header.fieldDescriptions();
    CHECK(fields.back().name == "extra bytes");
    CHECK(fields.back().count == 5);
    checkPoints(d, spec, point, false);
  }
  SECTION("a VLR that does not match the record: warning, raw field") {
    LasSpec spec;
    spec.pointFormat = 1;
    spec.pointCount = 50;
    spec.extraBytes = 5;
    spec.vlrs.push_back(extraBytesRecord({{"too big", 10, 0}}));
    writeLas(dir.file("bad.las"), spec, point);
    const Decoded d = decodeLas(dir.file("bad.las"));
    REQUIRE(d.result.ok());
    CHECK(hasWarning(d.header, HeaderWarningCode::ExtraBytesMismatch));
    CHECK(d.header.fieldDescriptions().back().name == "extra bytes");
  }
}

TEST_CASE("LAS: header variants that are valid", "[las][header]") {
  TempDir dir;
  const LasPointFn point = [](uint64_t i) { return refPoint(i); };
  SECTION("user-defined bytes after the header block") {
    LasSpec spec;
    spec.versionMinor = 3;
    spec.pointFormat = 3;
    spec.pointCount = 64;
    spec.headerPadding = 41;
    spec.vlrs.push_back(LasRecord{"SomeVendor", 7, std::string(100, 'v'), "vendor"});
    writeLas(dir.file("pad.las"), spec, point);
    const Decoded d = decodeLas(dir.file("pad.las"));
    REQUIRE(d.result.ok());
    CHECK(d.header.las->headerSize == 235 + 41);
    checkPoints(d, spec, point, false);
  }
  SECTION("1.4 with the legacy point count 0") {
    LasSpec spec;
    spec.versionMinor = 4;
    spec.pointFormat = 1;
    spec.pointCount = 77;
    spec.legacyCountZero = true;
    writeLas(dir.file("legacy0.las"), spec, point);
    const Decoded d = decodeLas(dir.file("legacy0.las"));
    REQUIRE(d.result.ok());
    CHECK(d.header.pointCount() == 77);
  }
  SECTION("an empty cloud") {
    LasSpec spec;
    spec.pointCount = 0;
    writeLas(dir.file("empty.las"), spec, point);
    const Decoded d = decodeLas(dir.file("empty.las"));
    REQUIRE(d.result.ok());
    CHECK(d.result.stats.loadedPointCount == 0);
  }
  SECTION("a VLR running past the point data: warning, the points are read") {
    LasSpec spec;
    spec.pointFormat = 0;
    spec.pointCount = 40;
    spec.vlrs.push_back(LasRecord{"Vendor", 1, std::string(30, 'a'), ""});
    spec.vlrs.push_back(LasRecord{"Vendor", 2, std::string(30, 'b'), ""});
    spec.offsetToPointDataOverride = 227 + 54 + 30 + 54 + 10;  // the second VLR overlaps the points
    const std::string bytes = buildLas(spec, point);
    // Rebuild the point data at the declared offset.
    LasSpec clean = spec;
    clean.vlrs.clear();
    clean.offsetToPointDataOverride = -1;
    const std::string points = buildLas(clean, point).substr(227);
    std::string file = bytes.substr(0, static_cast<size_t>(spec.offsetToPointDataOverride)) + points;
    writeBytes(dir.file("overflow.las"), file);
    const Decoded d = decodeLas(dir.file("overflow.las"));
    REQUIRE(d.result.ok());
    CHECK(hasWarning(d.header, HeaderWarningCode::VlrOverflow));
    checkPoints(d, spec, point, false);
  }
}

TEST_CASE("LAS: invalid headers are errors", "[las][header]") {
  TempDir dir;
  const LasPointFn point = [](uint64_t i) { return refPoint(i); };
  auto expect = [&](const LasSpec& spec, ReadErrorCode code, const std::string& token = {}) {
    const auto path = dir.file("bad.las");
    writeLas(path, spec, point);
    const ReadError e = headerError(path);
    CHECK(e.code == code);
    if (!token.empty()) CHECK(e.token == token);
  };
  LasSpec base;
  base.pointFormat = 1;
  base.pointCount = 20;

  SECTION("not a LAS file") {
    writeBytes(dir.file("pcd.las"), "VERSION 0.7\nFIELDS x y z\n");
    CHECK(headerError(dir.file("pcd.las")).code == ReadErrorCode::NotLas);
    writeBytes(dir.file("short.laz"), "LA");
    CHECK(headerError(dir.file("short.laz")).code == ReadErrorCode::NotLas);
  }
  SECTION("versions other than 1.2-1.4") {
    for (uint8_t minor : {uint8_t{0}, uint8_t{1}, uint8_t{5}}) {
      LasSpec spec = base;
      spec.versionMinor = minor;
      expect(spec, ReadErrorCode::UnsupportedVersion, "1." + std::to_string(minor));
    }
    std::string bytes = buildLas(base, point);
    bytes[24] = 2;  // LAS 2.2
    writeBytes(dir.file("v2.las"), bytes);
    const ReadError e = headerError(dir.file("v2.las"));
    CHECK(e.code == ReadErrorCode::UnsupportedVersion);
    CHECK(e.token == "2.2");
  }
  SECTION("point formats above 10") {
    LasSpec spec = base;
    spec.versionMinor = 4;
    spec.pointFormat = 11;
    expect(spec, ReadErrorCode::UnsupportedPointFormat, "11");
  }
  SECTION("short header size and record length") {
    LasSpec spec = base;
    spec.versionMinor = 4;
    spec.headerSizeOverride = 227;
    expect(spec, ReadErrorCode::InvalidHeader, "header size");
    spec = base;
    spec.recordLengthOverride = 27;
    expect(spec, ReadErrorCode::InvalidHeader, "point data record length");
  }
  SECTION("scale and offset") {
    LasSpec spec = base;
    spec.scale = {0.01, 0.0, 0.01};
    expect(spec, ReadErrorCode::InvalidHeader, "scale");
    spec.scale = {0.01, std::numeric_limits<double>::quiet_NaN(), 0.01};
    expect(spec, ReadErrorCode::InvalidHeader, "scale");
    spec.scale = {0.01, 0.01, 0.01};
    spec.offset = {0.0, std::numeric_limits<double>::infinity(), 0.0};
    expect(spec, ReadErrorCode::InvalidHeader, "offset");
  }
  SECTION("point counts") {
    LasSpec spec = base;
    spec.versionMinor = 4;
    spec.legacyCountOverride = 19;
    expect(spec, ReadErrorCode::PointCountMismatch);
    spec = base;
    spec.versionMinor = 4;
    spec.countOverride = int64_t{1} << 33;
    spec.legacyCountOverride = 0;
    expect(spec, ReadErrorCode::TooLarge);
  }
  SECTION("offsets") {
    LasSpec spec = base;
    spec.offsetToPointDataOverride = 100;
    expect(spec, ReadErrorCode::InvalidHeader, "offset to point data");
    spec = base;
    spec.countOverride = 21;  // one record more than the file holds
    expect(spec, ReadErrorCode::Truncated);
    spec = base;
    spec.versionMinor = 4;
    spec.evlrs.push_back(wktRecord("LOCAL_CS[\"x\"]"));
    spec.evlrStartOverride = 375 + 28 * 10;  // inside the point data
    expect(spec, ReadErrorCode::Truncated);
  }
}

TEST_CASE("LAS: compression is judged from the content, not the extension", "[las][laz]") {
  TempDir dir;
  const LasPointFn point = [](uint64_t i) { return refPoint(i); };
  LasSpec spec;
  spec.versionMinor = 4;
  spec.pointFormat = 6;
  spec.pointCount = 500;
  spec.vlrs = geoTiffRecords({{1024, 1}, {3072, 32650}, {3076, 9001}});

  SECTION("the compression bit: the header is read, the points are not") {
    std::string bytes = buildLas(spec, point);
    bytes[104] = static_cast<char>(6 | 0x80);
    bytes.resize(bytes.size() - 5000);  // compressed data is shorter
    for (const char* name : {"tile.laz", "tile.las"}) {
      CAPTURE(name);
      writeBytes(dir.file(name), bytes);
      CloudHeader h;
      REQUIRE(readCloudHeader(dir.file(name), h).ok());
      CHECK(h.compressed());
      CHECK(h.pointCount() == 500);
      CHECK(h.las->pointFormat == 6);
      CHECK(h.crs.epsg == 32650);
      DisplayBuffers buffers;
      const DecodeResult r = decodeCloud(dir.file(name), h, buffers.target(planDecode(h)), {}, nullptr);
      CHECK(r.error.code == ReadErrorCode::LazUnsupported);
    }
  }
  SECTION("the laszip VLR alone") {
    LasSpec laz = spec;
    laz.vlrs.push_back(LasRecord{"laszip encoded", 22204, std::string(52, '\0'), "by laszip"});
    writeLas(dir.file("vlr.las"), laz, point);
    CloudHeader h;
    REQUIRE(readCloudHeader(dir.file("vlr.las"), h).ok());
    CHECK(h.compressed());
  }
  SECTION("an uncompressed .laz file is read as LAS") {
    writeLas(dir.file("plain.laz"), spec, point);
    const Decoded d = decodeLas(dir.file("plain.laz"));
    REQUIRE(d.result.ok());
    CHECK_FALSE(d.header.compressed());
    checkPoints(d, spec, point, false);
  }
}

TEST_CASE("LAS: coordinate systems from GeoTIFF keys", "[las][crs]") {
  TempDir dir;
  const LasPointFn point = [](uint64_t i) { return refPoint(i); };
  auto headerWith = [&](std::vector<LasRecord> vlrs, uint8_t minor = 2) {
    LasSpec spec;
    spec.versionMinor = minor;
    spec.pointFormat = 1;
    spec.pointCount = 10;
    spec.vlrs = std::move(vlrs);
    writeLas(dir.file("crs.las"), spec, point);
    CloudHeader h;
    REQUIRE(readCloudHeader(dir.file("crs.las"), h).ok());
    return h;
  };
  SECTION("projected, metres, with a citation") {
    const CloudHeader h = headerWith(geoTiffRecords({{1024, 1}, {3072, 32650}, {3076, 9001}},
                                                    {{3073, "WGS 84 / UTM zone 50N"}}));
    CHECK(h.crs.source == CrsSource::GeoTiff);
    CHECK(h.crs.epsg == 32650);
    CHECK(h.crs.name == "WGS 84 / UTM zone 50N");
    CHECK_FALSE(h.crs.geographic);
    CHECK(h.crs.horizontal.kind == UnitKind::Metre);
    CHECK(h.crs.vertical.kind == UnitKind::Metre);  // the same as horizontal when not given
  }
  SECTION("feet, US survey feet and a vertical system") {
    CloudHeader h = headerWith(geoTiffRecords({{1024, 1}, {3072, 2227}, {3076, 9002}}));
    CHECK(h.crs.horizontal.kind == UnitKind::Foot);
    CHECK(h.crs.vertical.kind == UnitKind::Foot);
    h = headerWith(geoTiffRecords({{1024, 1}, {3072, 2227}, {3076, 9003}, {4096, 6360}, {4099, 9001}},
                                  {{4097, "NAVD88 height"}}));
    CHECK(h.crs.horizontal.kind == UnitKind::UsSurveyFoot);
    CHECK(h.crs.verticalEpsg == 6360);
    CHECK(h.crs.verticalName == "NAVD88 height");
    CHECK(h.crs.vertical.kind == UnitKind::Metre);
  }
  SECTION("a user-defined linear unit") {
    const CloudHeader h = headerWith(geoTiffRecords({{1024, 1}, {3072, 32767}, {3076, 32767}}, {}, {{3077, 0.5}}));
    CHECK(h.crs.epsg == 0);
    CHECK(h.crs.horizontal.kind == UnitKind::Other);
    CHECK(h.crs.horizontal.metresPerUnit == 0.5);
  }
  SECTION("geographic: degrees, vertical metres") {
    const CloudHeader h = headerWith(geoTiffRecords({{1024, 2}, {2048, 4326}}, {{2049, "WGS 84"}}));
    CHECK(h.crs.geographic);
    CHECK(h.crs.epsg == 4326);
    CHECK(h.crs.name == "WGS 84");
    CHECK(h.crs.horizontal.kind == UnitKind::Degree);
    CHECK(h.crs.vertical.kind == UnitKind::Metre);
  }
  SECTION("only an EPSG code: the unit is not inferred") {
    const CloudHeader h = headerWith(geoTiffRecords({{1024, 1}, {3072, 32650}}));
    CHECK(h.crs.epsg == 32650);
    CHECK(h.crs.horizontal.kind == UnitKind::Unspecified);
    CHECK(h.crs.vertical.kind == UnitKind::Unspecified);
  }
  SECTION("no coordinate system") {
    const CloudHeader h = headerWith({});
    CHECK(h.crs.source == CrsSource::None);
    CHECK(h.crs.horizontal.kind == UnitKind::Unspecified);
  }
  SECTION("a malformed key directory: warning") {
    const CloudHeader h = headerWith({LasRecord{"LASF_Projection", 34735, std::string("\x01\x00\x01\x00\x00\x00\x09\x00", 8), ""}});
    CHECK(h.crs.source == CrsSource::None);
    CHECK(hasWarning(h, HeaderWarningCode::CrsInvalid));
  }
  SECTION("WKT and GeoTIFF: the 1.4 WKT flag decides") {
    const std::string wkt = R"wkt(PROJCS["NAD83 / UTM zone 15N",GEOGCS["NAD83",DATUM["North_American_Datum_1983",SPHEROID["GRS 1980",6378137,298.257222101]],UNIT["degree",0.0174532925199433]],PROJECTION["Transverse_Mercator"],UNIT["metre",1],AUTHORITY["EPSG","26915"]])wkt";
    std::vector<LasRecord> both = geoTiffRecords({{1024, 1}, {3072, 32650}, {3076, 9001}});
    both.push_back(wktRecord(wkt));
    LasSpec spec;
    spec.versionMinor = 4;
    spec.pointFormat = 6;
    spec.pointCount = 10;
    spec.vlrs = both;
    spec.globalEncoding = 0x10;
    writeLas(dir.file("wkt.las"), spec, point);
    CloudHeader h;
    REQUIRE(readCloudHeader(dir.file("wkt.las"), h).ok());
    CHECK(h.crs.source == CrsSource::Wkt);
    CHECK(h.crs.epsg == 26915);
    spec.globalEncoding = 0;
    writeLas(dir.file("wkt.las"), spec, point);
    REQUIRE(readCloudHeader(dir.file("wkt.las"), h).ok());
    CHECK(h.crs.source == CrsSource::GeoTiff);
    CHECK(h.crs.epsg == 32650);
  }
}

TEST_CASE("LAS: coordinate system EVLRs at the end of a 1.4 file", "[las][crs]") {
  TempDir dir;
  const LasPointFn point = [](uint64_t i) { return refPoint(i); };
  LasSpec spec;
  spec.versionMinor = 4;
  spec.pointFormat = 6;
  spec.pointCount = 100;
  spec.globalEncoding = 0x10;
  // A waveform record first (its payload is never read), then the WKT.
  spec.evlrs.push_back(LasRecord{"LASF_Spec", 65535, std::string(5000, 'w'), "waveform"});
  spec.evlrs.push_back(wktRecord(R"wkt(GEOGCRS["WGS 84",CS[ellipsoidal,2],AXIS["latitude",north],AXIS["longitude",east],ANGLEUNIT["degree",0.0174532925199433],ID["EPSG",4326]])wkt"));
  writeLas(dir.file("evlr.las"), spec, point);
  const Decoded d = decodeLas(dir.file("evlr.las"));
  REQUIRE(d.result.ok());
  CHECK(d.header.crs.source == CrsSource::Wkt);
  CHECK(d.header.crs.geographic);
  CHECK(d.header.crs.epsg == 4326);
  CHECK(d.header.crs.horizontal.kind == UnitKind::Degree);
  checkPoints(d, spec, point, false);

  SECTION("an EVLR claiming more bytes than the file holds: warning") {
    std::string bytes = buildLas(spec, point);
    const size_t evlr = bytes.size() - (60 + spec.evlrs[1].payload.size()) - (60 + 5000);
    uint64_t huge = uint64_t{1} << 40;
    std::memcpy(&bytes[evlr + 20], &huge, 8);
    writeBytes(dir.file("huge.las"), bytes);
    CloudHeader h;
    REQUIRE(readCloudHeader(dir.file("huge.las"), h).ok());
    CHECK(hasWarning(h, HeaderWarningCode::EvlrSkipped));
    CHECK(h.crs.source == CrsSource::None);
  }
}

TEST_CASE("LAS: source quantization in metres with the coordinate system's units", "[las][crs]") {
  TempDir dir;
  const LasPointFn point = [](uint64_t i) { return refPoint(i); };
  auto quantization = [&](Vec3d scale, std::vector<LasRecord> vlrs) {
    LasSpec spec;
    spec.pointFormat = 0;
    spec.pointCount = 32;
    spec.scale = scale;
    spec.vlrs = std::move(vlrs);
    writeLas(dir.file("q.las"), spec, point);
    Decoded d = decodeLas(dir.file("q.las"));
    REQUIRE(d.result.ok());
    return d.result.stats;
  };
  const auto feet = geoTiffRecords({{1024, 1}, {3072, 2227}, {3076, 9002}});
  CloudStats s = quantization({0.01, 0.01, 0.01}, {});
  CHECK(s.sourceQuantization == 0.01);
  CHECK_FALSE(s.coarseQuantization());  // 0.01 is not above 1 cm (SPEC 8.1)
  s = quantization({0.011, 0.01, 0.001}, {});
  CHECK(s.coarseQuantization());
  s = quantization({0.05, 0.05, 0.01}, feet);
  CHECK(s.sourceQuantization == Catch::Approx(0.05 * 0.3048));
  CHECK(s.coarseQuantization());
  s = quantization({0.02, 0.02, 0.02}, feet);
  CHECK(s.sourceQuantization == Catch::Approx(0.02 * 0.3048));
  CHECK_FALSE(s.coarseQuantization());
  s = quantization({1e-7, 1e-7, 0.001}, geoTiffRecords({{1024, 2}, {2048, 4326}}));
  CHECK(s.sourceQuantization == Catch::Approx(1e-7 * kMetresPerDegree));
}

TEST_CASE("LAS: local magnitudes per axis group in the file's units, the 50 km check in metres", "[las][crs]") {
  TempDir dir;
  auto decode = [&](Vec3d scale, std::vector<LasRecord> vlrs, const LasPointFn& point) {
    LasSpec spec;
    spec.pointFormat = 0;
    spec.pointCount = 101;  // the origin is the middle point
    spec.scale = scale;
    spec.vlrs = std::move(vlrs);
    writeLas(dir.file("m.las"), spec, point);
    Decoded d = decodeLas(dir.file("m.las"));
    REQUIRE(d.result.ok());
    return d.result.stats;
  };
  // Geographic: x within +-0.005 degrees, z over 0-40 m around 20 m. The vertical
  // magnitude is the larger number, not the larger distance (maintainer's M6 check).
  CloudStats s = decode({1e-7, 1e-7, 0.001}, geoTiffRecords({{1024, 2}, {2048, 4326}}), [](uint64_t i) {
    LasPoint p;
    p.x = (static_cast<int32_t>(i) - 50) * 1000;
    p.z = static_cast<int32_t>(i) * 400;
    return p;
  });
  CHECK(s.maxLocalHorizontal == Catch::Approx(0.005));
  CHECK(s.maxLocalVertical == Catch::Approx(20.0));
  CHECK(s.maxLocalMetres == Catch::Approx(0.005 * kMetresPerDegree));
  CHECK_FALSE(s.largeLocalMagnitude());

  auto spanX = [](int32_t step) {
    return [step](uint64_t i) {
      LasPoint p;
      p.x = (static_cast<int32_t>(i) - 50) * step;
      return p;
    };
  };
  const auto feet = geoTiffRecords({{1024, 1}, {3072, 2227}, {3076, 9002}});
  // 60,000 ft is 18.3 km: no warning (it used to be compared in feet).
  s = decode({0.01, 0.01, 0.01}, feet, spanX(120000));
  CHECK(s.maxLocalHorizontal == Catch::Approx(60000.0));
  CHECK(s.maxLocalMetres == Catch::Approx(60000.0 * 0.3048));
  CHECK_FALSE(s.largeLocalMagnitude());
  // 200,000 ft is 61 km.
  s = decode({0.01, 0.01, 0.01}, feet, spanX(400000));
  CHECK(s.largeLocalMagnitude());
  // Units not specified: metres.
  s = decode({0.01, 0.01, 0.01}, {}, spanX(120000));
  CHECK(s.maxLocalMetres == Catch::Approx(60000.0));
  CHECK(s.largeLocalMagnitude());
}

TEST_CASE("LAS: the same shape far from the origin gives the same local coordinates", "[las][precision]") {
  TempDir dir;
  const LasPointFn point = [](uint64_t i) { return refPoint(i); };
  std::vector<std::vector<PackedPosition>> runs;
  for (const Vec3d& offset : {Vec3d{0, 0, 0}, Vec3d{1e6, 1e6, 0}, Vec3d{1e7, 1e7, 0}}) {
    LasSpec spec;
    spec.pointFormat = 1;
    spec.pointCount = 2000;
    spec.scale = {0.001, 0.001, 0.001};
    spec.offset = offset;
    writeLas(dir.file("far.las"), spec, point);
    DecodeOptions options;
    options.shuffleBlocks = false;
    const Decoded d = decodeLas(dir.file("far.las"), options);
    REQUIRE(d.result.ok());
    runs.push_back(d.buffers.positions);
  }
  for (size_t k = 0; k < runs[0].size(); ++k) {
    for (size_t r = 1; r < runs.size(); ++r) {
      REQUIRE(std::fabs(runs[r][k].x - runs[0][k].x) <= 1e-4f);
      REQUIRE(std::fabs(runs[r][k].y - runs[0][k].y) <= 1e-4f);
      REQUIRE(std::fabs(runs[r][k].z - runs[0][k].z) <= 1e-4f);
    }
  }
}

TEST_CASE("LAS: truncated and rewritten files are errors, never crashes", "[las][robustness]") {
  TempDir dir;
  const LasPointFn point = [](uint64_t i) { return refPoint(i); };
  LasSpec spec;
  spec.versionMinor = 4;
  spec.pointFormat = 7;
  spec.pointCount = 3000;
  spec.vlrs = geoTiffRecords({{1024, 1}, {3072, 32650}, {3076, 9001}}, {{3073, "UTM 50N"}});
  spec.evlrs.push_back(wktRecord(R"wkt(VERT_CS["NAVD88",UNIT["metre",1]])wkt"));
  const std::string original = buildLas(spec, point);
  const auto path = dir.file("cut.las");

  SECTION("cut at random positions") {
    SplitMix64 rng(7);
    int errors = 0;
    for (int n = 0; n < 200; ++n) {
      const auto cut = static_cast<size_t>(rng.next() % original.size());
      writeBytes(path, original.substr(0, cut));
      const Decoded d = decodeLas(path);
      CHECK(d.result.error.code != ReadErrorCode::Internal);
      // Only the EVLR may be cut off without an error (it follows the points).
      if (d.result.ok()) CHECK(cut >= original.size() - 60 - spec.evlrs[0].payload.size());
      else ++errors;
    }
    CHECK(errors > 150);
  }
  SECTION("corrupted header bytes") {
    SplitMix64 rng(11);
    for (int n = 0; n < 300; ++n) {
      std::string bytes = original;
      const auto at = static_cast<size_t>(rng.next() % 600);
      bytes[at] = static_cast<char>(rng.next());
      writeBytes(path, bytes);
      const Decoded d = decodeLas(path);  // any result but an internal error; ASan checks the reads
      CHECK(d.result.error.code != ReadErrorCode::Internal);
    }
  }
  SECTION("rewritten between the header and the decode: stale") {
    writeBytes(path, original);
    CloudHeader h;
    REQUIRE(readCloudHeader(path, h).ok());
    writeBytes(path, original);
    bumpModificationTime(path);
    DisplayBuffers buffers;
    CHECK(decodeCloud(path, h, buffers.target(planDecode(h)), {}, nullptr).stale());
  }
  SECTION("cancelled") {
    writeBytes(path, original);
    CloudHeader h;
    REQUIRE(readCloudHeader(path, h).ok());
    std::atomic<bool> cancel{true};
    DisplayBuffers buffers;
    CHECK(decodeCloud(path, h, buffers.target(planDecode(h)), {}, &cancel).cancelled());
  }
}
