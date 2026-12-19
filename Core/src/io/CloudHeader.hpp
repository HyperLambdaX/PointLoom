#pragma once

// Format-neutral header (SPEC 8.1, reader layering): what scanning, the workspace,
// loading, Dataset and the display decoder need from any point cloud file.
//
// `layout` describes the records in the PCD header structure, so one
// RecordReader reads every format: for PCD it is the parsed header itself;
// for LAS the point records as binary records (X, Y, Z as I4, intensity U2,
// classification U1, red / green / blue U2 ...) with their display roles.
// World coordinates are raw * scale + offset per axis (PCD: 1 and 0).

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "io/CoordinateSystem.hpp"
#include "io/PcdHeader.hpp"
#include "pointloom/data/Bounds.hpp"

namespace pointloom::io {

enum class CloudFormat : uint8_t { Pcd, Las };

/// One field as the Inspector lists it.
struct FieldDescription {
  std::string name;
  char typeChar = 'F';  // 'F', 'I' or 'U'
  uint32_t size = 0;    // bytes per element (0 for a bit field)
  uint32_t count = 1;
  uint32_t bits = 0;    // > 0: a bit field of this many bits
  bool scaled = false;  // LAS Extra Bytes scale/offset declared
  double scale[3] = {1.0, 1.0, 1.0};
  double offset[3] = {0.0, 0.0, 0.0};
};

/// What only a LAS header tells (SPEC 8.1, LAS format details; 9.4 Inspector).
struct LasInfo {
  uint8_t versionMajor = 1;
  uint8_t versionMinor = 2;
  uint8_t pointFormat = 0;  // without the compression bits
  uint16_t recordLength = 0;
  uint16_t standardRecordLength = 0;  // of the point format; the rest is extra bytes
  uint32_t extraBytesFirstField = 0;  // index into fields[] where extra bytes descriptors start
  bool compressed = false;            // LAZ, judged from the content
  uint16_t fileSourceId = 0;
  uint16_t globalEncoding = 0;
  std::string systemIdentifier;
  std::string generatingSoftware;
  uint16_t creationDay = 0;
  uint16_t creationYear = 0;
  uint16_t headerSize = 0;
  uint32_t offsetToPointData = 0;
  uint32_t vlrCount = 0;
  uint32_t evlrCount = 0;
  Vec3d scale{1.0, 1.0, 1.0};
  Vec3d offset;
  Vec3d headerMin;  // bounds as stored in the header (shown, never used)
  Vec3d headerMax;
  std::vector<FieldDescription> fields;
};

struct CloudHeader {
  CloudFormat format = CloudFormat::Pcd;
  PcdHeader layout;
  Vec3d scale{1.0, 1.0, 1.0};
  Vec3d offset;
  bool scaled = false;  // apply scale / offset to x, y, z
  /// Bits of the label field that hold the class (LAS 0-5: the low 5 bits).
  uint32_t labelMask = 0xFFFFFFFFu;
  /// Field and bit of the LAS withheld flag; -1 without one.
  int withheldField = -1;
  uint8_t withheldMask = 0;
  CoordinateSystem crs;  // CrsSource::None for PCD
  std::shared_ptr<const LasInfo> las;  // LAS only

  const FileRevision& revision() const noexcept { return layout.revision; }
  uint64_t pointCount() const noexcept { return layout.pointCount; }
  bool hasIntensity() const noexcept { return layout.hasIntensity(); }
  bool hasColor() const noexcept { return layout.hasColor(); }
  bool hasLabel() const noexcept { return layout.hasLabel(); }
  const std::vector<HeaderWarning>& warnings() const noexcept { return layout.warnings; }
  /// LAZ: the header is known, the points cannot be decoded.
  bool compressed() const noexcept { return las != nullptr && las->compressed; }
  /// The fields as the Inspector lists them.
  std::vector<FieldDescription> fieldDescriptions() const;

  static CloudHeader fromPcd(PcdHeader header);
};

/// True for the file names the scanner lists: .pcd, .las and .laz (any case).
bool hasCloudExtension(std::string_view fileName) noexcept;
/// .las or .laz (any case).
bool hasLasExtension(std::string_view fileName) noexcept;

/// Stats `path` and reads its header: LAS for .las / .laz, PCD otherwise.
/// When the file could be stat'ed, out.revision() is set even on failure.
ReadError readCloudHeader(const std::filesystem::path& path, CloudHeader& out);

/// Spacing of the source coordinates in metres (SPEC 8.1 item 7): PCD float
/// spacing at the largest magnitude of `sourceBounds` (1 for integers), LAS the
/// scale; each axis converted with its unit, the largest of the three.
double sourceQuantizationMetres(const CloudHeader& header, const Bounds3d& sourceBounds) noexcept;

}  // namespace pointloom::io
