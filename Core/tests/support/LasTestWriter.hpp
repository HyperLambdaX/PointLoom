#pragma once

// Test-only LAS writer (1.2-1.4, point formats 0-10, extra bytes, padded
// headers, VLRs and EVLRs, compression flags) plus builders for coordinate
// system records. It shares assumptions with the reader; the laspy fixtures
// (tests/fixtures/las/) are the independent check of the format.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "pointloom/Types.hpp"

namespace pointloom::test {

/// One point record. Fields a point format lacks are not written.
struct LasPoint {
  int32_t x = 0, y = 0, z = 0;  // raw integers; world = raw * scale + offset
  uint16_t intensity = 0;
  uint8_t returnNumber = 1;
  uint8_t returnCount = 1;
  uint8_t classification = 0;  // formats 0-5 keep the low 5 bits
  bool synthetic = false;
  bool keyPoint = false;
  bool withheld = false;
  bool overlap = false;  // formats 6-10
  int16_t scanAngle = 0;
  uint8_t userData = 0;
  uint16_t pointSourceId = 0;
  double gpsTime = 0.0;
  uint16_t red = 0, green = 0, blue = 0;
  uint16_t nir = 0;
};

struct LasRecord {
  std::string userId;
  uint16_t recordId = 0;
  std::string payload;
  std::string description;
};

struct LasSpec {
  uint8_t versionMinor = 2;
  uint8_t pointFormat = 0;
  uint16_t extraBytes = 0;     // appended to every record (pattern bytes)
  uint16_t headerPadding = 0;  // user-defined bytes after the standard header
  uint64_t pointCount = 0;
  Vec3d scale{0.01, 0.01, 0.01};
  Vec3d offset;
  uint16_t globalEncoding = 0;
  uint8_t formatFlags = 0;  // or-ed into the point format byte (0x80: LAZ)
  bool legacyCountZero = false;  // 1.4: write 0 in the legacy point count
  int64_t legacyCountOverride = -1;  // >= 0: write this legacy count instead
  int64_t countOverride = -1;        // >= 0: write this point count (1.4: the 64-bit one)
  std::vector<LasRecord> vlrs;
  std::vector<LasRecord> evlrs;  // 1.4, after the point data
  int64_t evlrStartOverride = -1;
  int64_t headerSizeOverride = -1;
  int64_t offsetToPointDataOverride = -1;
  int64_t recordLengthOverride = -1;
  std::string systemIdentifier = "PointLoom tests";
  std::string generatingSoftware = "LasTestWriter";

  uint16_t standardRecordLength() const noexcept;
  uint16_t recordLength() const noexcept { return static_cast<uint16_t>(standardRecordLength() + extraBytes); }
};

using LasPointFn = std::function<LasPoint(uint64_t record)>;

/// Complete file contents.
std::string buildLas(const LasSpec& spec, const LasPointFn& point);
void writeLas(const std::filesystem::path& path, const LasSpec& spec, const LasPointFn& point);

/// GeoTIFF keys: {keyId, value} for SHORT keys, citations go to GeoAsciiParams.
struct GeoKeyShort {
  uint16_t id;
  uint16_t value;
};
struct GeoKeyAscii {
  uint16_t id;
  std::string text;
};
struct GeoKeyDouble {
  uint16_t id;
  double value;
};
/// The three LASF_Projection records (34735, and 34736 / 34737 when needed).
std::vector<LasRecord> geoTiffRecords(const std::vector<GeoKeyShort>& shorts, const std::vector<GeoKeyAscii>& ascii = {},
                                      const std::vector<GeoKeyDouble>& doubles = {});
/// LASF_Projection 2112 with a NUL-terminated WKT.
LasRecord wktRecord(const std::string& wkt);
/// LASF_Spec 4 with one descriptor per (name, data type, options).
struct ExtraBytesField {
  std::string name;
  uint8_t type = 0;
  uint8_t options = 0;
};
LasRecord extraBytesRecord(const std::vector<ExtraBytesField>& fields);

}  // namespace pointloom::test
