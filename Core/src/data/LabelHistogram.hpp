#pragma once

// Exact per-value point counts of a label field (SPEC 8.6: the Label legend
// lists every class present and its points). Counted over all points while
// decoding, never on a sample, so a rare class (16 insulators, say) is never
// missed.

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "data/CloudStats.hpp"

namespace pointloom {

class LabelHistogram {
 public:
  /// Values below this are counted in a flat table (U1 and U2 labels).
  static constexpr uint32_t kDirectValues = 65536;
  /// At most this many larger distinct values are tracked; points with further
  /// values are only counted in untracked().
  static constexpr size_t kMaxSparseValues = 4096;

  LabelHistogram();

  void add(uint32_t value) {
    if (value < kDirectValues) {
      ++direct_[value];
    } else {
      addSparse(value);
    }
  }

  /// Every tracked value with at least one point, ascending.
  std::vector<LabelCount> counts() const;
  uint64_t untracked() const noexcept { return untracked_; }

 private:
  void addSparse(uint32_t value);

  // Point counts never exceed 2^32 - 1 (the reader's limit, D11).
  std::vector<uint32_t> direct_;
  std::unordered_map<uint32_t, uint64_t> sparse_;
  uint32_t lastSparseValue_ = 0;
  uint64_t* lastSparseCount_ = nullptr;  // map nodes are stable across rehashing
  uint64_t untracked_ = 0;
};

}  // namespace pointloom
