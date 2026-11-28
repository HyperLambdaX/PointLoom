#pragma once

// Display order -> source record mapping (SPEC 8.2, ADR-014). Not stored per
// point: the display buffers hold whole 32-record blocks in a shuffled order,
// minus the records whose x, y, z were not finite. Kept per loaded block:
//   - the source block id (the block order = the shuffle),
//   - a 32-bit mask of the records that made it into the display buffers,
//   - the number of display points before the block (for O(log n) lookups).
// 12 bytes per 32 records, about 0.375 bytes per point.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pointloom {

class IndexMap {
 public:
  static constexpr uint32_t kBlockSize = 32;

  IndexMap() = default;
  /// `blockOrder[r]` is the source block shown at display rank r and
  /// `validMasks[r]` its records present in the display buffers.
  IndexMap(uint64_t sourceRecordCount, std::vector<uint32_t> blockOrder, std::vector<uint32_t> validMasks);

  uint64_t sourceRecordCount() const noexcept { return sourceRecordCount_; }
  uint64_t loadedBlockCount() const noexcept { return blockOrder_.size(); }
  /// Number of points in the display buffers.
  uint64_t displayCount() const noexcept { return prefix_.empty() ? 0 : prefix_.back(); }

  /// Source record of display point `displayIndex` (< displayCount()).
  uint64_t sourceRecord(uint64_t displayIndex) const noexcept;

  const std::vector<uint32_t>& blockOrder() const noexcept { return blockOrder_; }
  const std::vector<uint32_t>& validMasks() const noexcept { return validMasks_; }

  /// Bytes held by this map (counted in the memory budget, SPEC 8.4).
  size_t memoryBytes() const noexcept;

 private:
  uint64_t sourceRecordCount_ = 0;
  std::vector<uint32_t> blockOrder_;
  std::vector<uint32_t> validMasks_;
  std::vector<uint32_t> prefix_;  // loadedBlockCount() + 1 entries
};

}  // namespace pointloom
