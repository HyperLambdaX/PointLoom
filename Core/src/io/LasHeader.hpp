#pragma once

// LAS 1.2-1.4 headers (SPEC 8.1, LAS format details): the public header block, the
// VLRs and, in 1.4, the coordinate system EVLRs at the end of the file. The
// point records become a binary record layout (CloudHeader::layout) that the
// shared RecordReader reads; xyz = int32 * scale + offset.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "io/CloudHeader.hpp"

namespace pointloom::io {

/// Standard record length of LAS point formats 0-10 (0 for other formats).
uint16_t lasStandardRecordLength(uint8_t pointFormat) noexcept;

/// Header block sizes of LAS 1.2 / 1.3 / 1.4.
inline constexpr uint16_t kLas12HeaderSize = 227;
inline constexpr uint16_t kLas13HeaderSize = 235;
inline constexpr uint16_t kLas14HeaderSize = 375;
/// The VLR area read with the header (larger areas are skipped with a warning).
inline constexpr uint64_t kMaxLasVlrAreaBytes = uint64_t{4} << 20;
/// EVLRs: how many headers are read, and the largest coordinate system record.
inline constexpr uint32_t kMaxLasEvlrs = 256;
inline constexpr uint64_t kMaxLasEvlrBytes = uint64_t{1} << 20;

/// Coordinate system records found in VLRs or EVLRs (LASF_Projection).
struct LasCrsRecords {
  std::vector<uint8_t> geoKeys;     // 34735 GeoKeyDirectory
  std::vector<uint8_t> geoDoubles;  // 34736 GeoDoubleParams
  std::string geoAscii;             // 34737 GeoAsciiParams
  std::string wkt;                  // 2112 OGC coordinate system WKT
  bool hasGeoKeys = false;
  bool hasGeoDoubles = false;
  bool hasGeoAscii = false;
  bool hasWkt = false;
};

struct LasParseResult {
  CloudHeader header;
  ReadError error;
  /// The VLR area extends past `length`: call again with at least this many bytes.
  uint64_t needBytes = 0;
  LasCrsRecords crs;      // from the VLRs; not applied to header.crs yet
  uint64_t evlrStart = 0;  // 1.4: offset of the first EVLR (0: none)
};

/// Parses the header block and the VLRs from the first `length` bytes of a
/// file of `fileSize` bytes. EVLRs are not read here (they need file access),
/// and the coordinate system records are returned, not applied (applyLasCrs).
LasParseResult parseLasHeader(const uint8_t* data, size_t length, uint64_t fileSize);

/// Sets header.crs from the records: WKT when the 1.4 global encoding says so
/// (or when it is the only one), GeoTIFF otherwise (SPEC 8.1).
void applyLasCrs(CloudHeader& header, const LasCrsRecords& records);

/// Stats `path`, reads the header and VLRs, then the coordinate system EVLRs.
/// Reads only the header area and EVLR headers; never the point data.
ReadError readLasHeader(const std::filesystem::path& path, CloudHeader& out);

}  // namespace pointloom::io
