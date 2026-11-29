#include "loading/CloudCache.hpp"

#include <algorithm>
#include <iterator>

namespace pointloom::loading {

const CloudCache::Entry* CloudCache::find(FileId file) const noexcept {
  auto it = entries_.find(file);
  return it == entries_.end() ? nullptr : &it->second;
}

void CloudCache::put(DisplayCloud cloud, uint64_t bytes, double lastUsed, bool shown) {
  const FileId file = cloud.file;
  Entry entry{std::move(cloud), bytes, lastUsed, shown};
  entries_.insert_or_assign(file, std::move(entry));
}

std::optional<DisplayCloud> CloudCache::take(FileId file) {
  auto it = entries_.find(file);
  if (it == entries_.end()) return std::nullopt;
  DisplayCloud cloud = std::move(it->second.cloud);
  entries_.erase(it);
  return cloud;
}

std::vector<DisplayCloud> CloudCache::takeAll() {
  std::vector<DisplayCloud> clouds;
  clouds.reserve(entries_.size());
  for (auto& [file, entry] : entries_) clouds.push_back(std::move(entry.cloud));
  entries_.clear();
  return clouds;
}

uint64_t CloudCache::bytes() const noexcept {
  uint64_t total = 0;
  for (const auto& [file, entry] : entries_) total += entry.bytes;
  return total;
}

EvictionPlan planEviction(std::vector<EvictionCandidate> candidates, uint64_t bytesNeeded, int keepRanksUpTo) {
  // Window entries that must stay are not candidates at all.
  candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                  [&](const EvictionCandidate& c) { return c.rank >= 0 && c.rank <= keepRanksUpTo; }),
                   candidates.end());
  std::stable_sort(candidates.begin(), candidates.end(), [](const EvictionCandidate& a, const EvictionCandidate& b) {
    const bool aOutside = a.rank < 0, bOutside = b.rank < 0;
    if (aOutside != bOutside) return aOutside;                      // outside the window first
    if (aOutside) return a.lastUsed != b.lastUsed ? a.lastUsed < b.lastUsed : a.file < b.file;  // LRU
    return a.rank > b.rank;                                         // lowest priority first
  });
  EvictionPlan plan;
  for (const EvictionCandidate& c : candidates) {
    if (plan.bytes >= bytesNeeded) break;
    plan.victims.push_back(c.file);
    plan.bytes += c.bytes;
  }
  plan.enough = plan.bytes >= bytesNeeded;
  return plan;
}

std::vector<FileId> prefetchOrder(const std::vector<FileId>& navigation, FileId current, int direction, int reach) {
  std::vector<FileId> order;
  const auto it = std::find(navigation.begin(), navigation.end(), current);
  if (it == navigation.end()) return order;
  const auto index = static_cast<int64_t>(std::distance(navigation.begin(), it));
  const int64_t forward = direction < 0 ? -1 : 1;
  const auto size = static_cast<int64_t>(navigation.size());
  for (int64_t step = 1; step <= reach; ++step) {
    for (const int64_t k : {index + forward * step, index - forward * step}) {
      if (k >= 0 && k < size) order.push_back(navigation[static_cast<size_t>(k)]);
    }
  }
  return order;
}

}  // namespace pointloom::loading
