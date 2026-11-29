#pragma once

// The point budget (SPEC 8.6): while the camera keeps changing, the drawn
// clouds share at most N points per frame in proportion to their loaded
// points, and each draws a prefix of its (block-shuffled) buffer.

#include <cstdint>
#include <vector>

namespace pointloom::render {

inline constexpr uint64_t kDefaultPointBudget = 3'000'000;

/// Points each cloud draws this frame. Everything when the clouds fit the budget.
inline std::vector<uint64_t> pointBudgetShares(const std::vector<uint64_t>& loaded, uint64_t budget) {
  uint64_t total = 0;
  for (uint64_t n : loaded) total += n;
  if (total <= budget) return loaded;
  std::vector<uint64_t> shares;
  shares.reserve(loaded.size());
  for (uint64_t n : loaded) {
    // n * budget / total without overflow (n, budget < 2^35 in practice, but stay safe).
    const long double share = static_cast<long double>(n) * static_cast<long double>(budget) / static_cast<long double>(total);
    shares.push_back(static_cast<uint64_t>(share));
  }
  return shares;
}

}  // namespace pointloom::render
