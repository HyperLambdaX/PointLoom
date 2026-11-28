#pragma once

// Display cloud (SPEC 8.2, ADR-014): origin and local float32 positions plus
// display attributes in GPU allocations, statistics, and the index map back
// to the source records. Read-only once built and shareable
// (std::shared_ptr<const RenderCloud>). It does not know which file, if any,
// it came from, so a processing step's output can be displayed the same way.

#include <cstdint>

#include "data/CloudStats.hpp"
#include "data/IndexMap.hpp"
#include "pointloom/backend/GpuAllocator.hpp"

namespace pointloom {

struct RenderCloud {
  AllocationId positions = 0;  // PackedPosition per point, world - stats.origin
  AllocationId intensity = 0;  // 0 when absent
  AllocationId rgba = 0;
  AllocationId label = 0;
  uint64_t pointCount = 0;  // points in the buffers, in display order
  CloudStats stats;
  IndexMap indexMap;

  const Vec3d& origin() const noexcept { return stats.origin; }
};

}  // namespace pointloom
