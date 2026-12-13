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

 private:
  std::filesystem::path path_;
  io::CloudHeader header_;
  double sourceQuantization_ = 0.0;
};

}  // namespace pointloom
