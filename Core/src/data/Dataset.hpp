#pragma once

// Data source of a point cloud (SPEC 8.2, ADR-014): the file's path, revision,
// field list and coordinate information, and the ability to read any field
// again at full precision. Processing algorithms read from here, never from
// the display buffers (which may be sampled, reordered and float32).

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "io/CloudHeader.hpp"
#include "io/RecordReader.hpp"
#include "pointloom/Types.hpp"

namespace pointloom {

struct SourcePointField {
  std::string name;
  char typeChar = 'F';  // 'F', 'I', or 'U'
  uint32_t count = 1;
  std::vector<double> floats;
  std::vector<int64_t> signedInts;
  std::vector<uint64_t> unsignedInts;
};

struct SourcePointRecord {
  uint64_t recordIndex = 0;
  Vec3d position;
  bool hasIntensity = false;
  double intensity = 0.0;
  bool hasColor = false;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  bool hasLabel = false;
  uint32_t label = 0;
  std::vector<SourcePointField> fields;
};

class Dataset {
 public:
  Dataset(std::filesystem::path path, io::CloudHeader header, double sourceQuantization);

  const std::filesystem::path& path() const noexcept { return path_; }
  const io::FileRevision& revision() const noexcept { return header_.revision(); }
  /// Format, record layout, coordinate system and header warnings.
  const io::CloudHeader& header() const noexcept { return header_; }
  /// The record fields (LAS: the byte-level fields of the point records,
  /// including the withheld flag's byte).
  const std::vector<io::PcdField>& fields() const noexcept { return header_.layout.fields; }
  uint64_t sourcePointCount() const noexcept { return header_.pointCount(); }
  double sourceQuantization() const noexcept { return sourceQuantization_; }

  /// Element `component` of field `fieldIndex` for every record, in file
  /// order, as double (one sequential pass). The x, y, z fields come as world
  /// coordinates (LAS: raw * scale + offset). `out` holds sourcePointCount()
  /// values. Stale if the file changed since the header was read.
  io::ReadError readFieldAsDouble(size_t fieldIndex, uint32_t component, double* out,
                                  const io::ReadControl& control = {}) const;

  /// x, y, z of `records` (ascending, no duplicates) at full precision, in one
  /// sequential pass that stops after the last requested record.
  io::ReadError readPositions(const std::vector<uint64_t>& records, std::vector<Vec3d>& out,
                              const io::ReadControl& control = {}) const;

  /// Full-precision coordinates and attributes of a single source record.
  /// Uncompressed binary LAS and PCD read only that record via pread();
  /// ASCII and binary_compressed PCD fall back to sequential RecordReader.
  /// `lasRgbShift`: -1 = per-point auto-detect, 0 = 8-bit low byte, 8 = 16-bit high byte.
  io::ReadError readPointRecord(uint64_t recordIndex, SourcePointRecord& out,
                                const io::ReadControl& control = {}, int lasRgbShift = -1) const;

 private:
  std::filesystem::path path_;
  io::CloudHeader header_;
  double sourceQuantization_ = 0.0;
};

}  // namespace pointloom
