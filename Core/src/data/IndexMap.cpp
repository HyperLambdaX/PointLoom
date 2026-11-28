#include "data/IndexMap.hpp"

#include <algorithm>
#include <bit>
#include <utility>

namespace pointloom {

IndexMap::IndexMap(uint64_t sourceRecordCount, std::vector<uint32_t> blockOrder, std::vector<uint32_t> validMasks)
    : sourceRecordCount_(sourceRecordCount), blockOrder_(std::move(blockOrder)), validMasks_(std::move(validMasks)) {
  validMasks_.resize(blockOrder_.size(), 0);
  blockOrder_.shrink_to_fit();
  validMasks_.shrink_to_fit();
  prefix_.resize(blockOrder_.size() + 1);
  uint32_t running = 0;
  prefix_[0] = 0;
  for (size_t r = 0; r < blockOrder_.size(); ++r) {
    running += static_cast<uint32_t>(std::popcount(validMasks_[r]));
    prefix_[r + 1] = running;
  }
}

uint64_t IndexMap::sourceRecord(uint64_t displayIndex) const noexcept {
  if (displayIndex >= displayCount()) return sourceRecordCount_;  // out of range
  // First rank whose end (prefix_[r + 1]) is beyond displayIndex.
  const auto it = std::upper_bound(prefix_.begin() + 1, prefix_.end(), static_cast<uint32_t>(displayIndex));
  const auto rank = static_cast<size_t>(it - (prefix_.begin() + 1));
  uint32_t mask = validMasks_[rank];
  for (uint64_t skip = displayIndex - prefix_[rank]; skip > 0; --skip) mask &= mask - 1;  // drop lower set bits
  const auto offset = static_cast<uint64_t>(std::countr_zero(mask));
  return uint64_t{blockOrder_[rank]} * kBlockSize + offset;
}

size_t IndexMap::memoryBytes() const noexcept {
  return (blockOrder_.capacity() + validMasks_.capacity() + prefix_.capacity()) * sizeof(uint32_t);
}

}  // namespace pointloom
