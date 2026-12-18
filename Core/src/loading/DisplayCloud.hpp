#pragma once

// A display cloud (RenderCloud in SPEC 8.2) together with where it came from:
// the file, the workspace and the file revision it was decoded from.

#include <cstdint>
#include <string>
#include <vector>

#include "data/CloudStats.hpp"
#include "data/IndexMap.hpp"
#include "io/FileAccess.hpp"
#include "io/CloudDecoder.hpp"
#include "pointloom/backend/GpuAllocator.hpp"
#include "pointloom/data/PointLayout.hpp"

namespace pointloom {

struct DisplayCloud {
  /// Owner key of the CPU memory charged for this cloud (the id of the job
  /// that produced it), see loading::MemoryLedger.
  uint64_t key = 0;
  FileId file = 0;     // 0 for the synthetic debug cloud
  std::string sourceName;  // survives removal of the row while a replacement loads
  uint64_t epoch = 0;  // workspace it belongs to
  AllocationId positions = 0;
  AllocationId intensity = 0;  // 0 when absent
  AllocationId rgba = 0;
  AllocationId label = 0;
  /// CPU view of the positions, for turning a pick id into coordinates. Valid
  /// while the allocation lives (shared memory, MemoryModel::Unified).
  const PackedPosition* positionData = nullptr;
  uint64_t pointCount = 0;
  bool subset = false;
  bool wideColor = false;  // only part of the blocks was loaded (SPEC 8.1)
  CloudStats stats;
  IndexMap indexMap;
  io::FileRevision revision;  // of the file when it was decoded
  /// Units of the coordinates from the file's coordinate system (SPEC 8.1).
  io::AxisUnit horizontalUnit;
  io::AxisUnit verticalUnit;
  bool geographic = false;
  io::CloudFormat format = io::CloudFormat::Pcd;  // picks the automatic label palette
  io::DecodeTimings timings;  // decoding (or generating) stages
  double publishMs = 0.0;     // from the end of decoding until the GPU could use it

  std::vector<AllocationId> allocations() const {
    std::vector<AllocationId> ids;
    for (AllocationId id : {positions, intensity, rgba, label}) {
      if (id != 0) ids.push_back(id);
    }
    return ids;
  }
};

}  // namespace pointloom
