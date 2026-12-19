#pragma once

// Coordinate reference systems as LAS files declare them (SPEC 8.1, coordinate reference systems):
// GeoTIFF keys or WKT (1 and 2). Only recognized and shown: no EPSG database,
// no reprojection, coordinates are never converted. The units label the
// numbers in the UI; metresPerUnit only converts the source quantization.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace pointloom::io {

enum class UnitKind : uint8_t { Unspecified, Metre, Foot, UsSurveyFoot, Degree, Other };

/// The unit of one set of axes (horizontal or vertical).
struct AxisUnit {
  UnitKind kind = UnitKind::Unspecified;
  /// Metres per unit: exact for linear units, the arc length on the equator
  /// for angular ones (~111.32 km per degree), 1 when unspecified.
  double metresPerUnit = 1.0;
  std::string name;  // as declared, for Other (and informational for the rest)

  bool specified() const noexcept { return kind != UnitKind::Unspecified; }
};

/// Metres per degree used to convert angular quantization (equatorial arc).
inline constexpr double kMetresPerDegree = 6378137.0 * 3.14159265358979323846 / 180.0;

enum class CrsSource : uint8_t { None, GeoTiff, Wkt };

struct CoordinateSystem {
  CrsSource source = CrsSource::None;
  std::string name;  // WKT top-level name, or the GeoTIFF citation
  uint32_t epsg = 0;  // horizontal (projected or geographic) EPSG code; 0 = unknown
  std::string verticalName;
  uint32_t verticalEpsg = 0;
  bool geographic = false;  // horizontal axes in angular units
  AxisUnit horizontal;
  AxisUnit vertical;
  std::string wkt;  // as stored (WKT source only)
};

/// A linear unit from its size in metres (1, 0.3048 and 1200/3937 are recognized).
AxisUnit linearUnit(double metresPerUnit, std::string name);
/// An angular unit from its size in radians (pi/180 is a degree).
AxisUnit angularUnit(double radiansPerUnit, std::string name);
/// EPSG unit codes as used by GeoTIFF (9001 metre, 9002 foot, 9003 US survey
/// foot, 9102 degree, ...). Unknown codes are Unspecified.
AxisUnit unitFromEpsgCode(uint32_t code);

/// Parses WKT 1 or 2 (SPEC 8.1). False when it cannot be parsed; `out` is then unchanged.
bool parseWkt(std::string_view wkt, CoordinateSystem& out);

/// Parses the GeoTIFF keys of LAS records 34735 (directory), 34736 (doubles)
/// and 34737 (ASCII). False when the directory is malformed.
bool parseGeoTiffKeys(const uint8_t* directory, size_t directoryBytes, const uint8_t* doubles, size_t doubleBytes,
                      std::string_view ascii, CoordinateSystem& out);

/// Vertical unit defaults (SPEC 8.1): when only the horizontal unit is known,
/// the vertical one is the same; with angular horizontal units it is metres.
void completeUnits(CoordinateSystem& crs);

}  // namespace pointloom::io
