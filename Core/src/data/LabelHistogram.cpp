#include "data/LabelHistogram.hpp"

#include <algorithm>

namespace pointloom {

LabelHistogram::LabelHistogram() : direct_(kDirectValues, 0u) {}

void LabelHistogram::addSparse(uint32_t value) {
  // Labels usually come in runs (one segment after another): skip the lookup.
  if (lastSparseCount_ != nullptr && value == lastSparseValue_) {
    ++*lastSparseCount_;
    return;
  }
  auto it = sparse_.find(value);
  if (it == sparse_.end()) {
    if (sparse_.size() >= kMaxSparseValues) {
      ++untracked_;
      return;
    }
    it = sparse_.emplace(value, 0).first;
  }
  ++it->second;
  lastSparseValue_ = value;
  lastSparseCount_ = &it->second;
}

std::vector<LabelCount> LabelHistogram::counts() const {
  std::vector<LabelCount> out;
  for (uint32_t v = 0; v < kDirectValues; ++v) {
    if (direct_[v] != 0) out.push_back(LabelCount{v, direct_[v]});
  }
  const size_t direct = out.size();
  for (const auto& [value, points] : sparse_) out.push_back(LabelCount{value, points});
  std::sort(out.begin() + static_cast<std::ptrdiff_t>(direct), out.end(),
            [](const LabelCount& a, const LabelCount& b) { return a.value < b.value; });
  return out;
}

}  // namespace pointloom
