#pragma once

// Display clouds kept after they left the screen or arrived by prefetch
// (SPEC 8.4), and the rules for which to give up when memory runs short.
// Pure bookkeeping: the engine releases the allocations of what it evicts.

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "loading/DisplayCloud.hpp"

namespace pointloom::loading {

class CloudCache {
 public:
  struct Entry {
    DisplayCloud cloud;
    uint64_t bytes = 0;     // allocator memory + index map
    double lastUsed = 0.0;  // when it was put here (it was on screen or prefetched then)
    bool shown = false;     // false: prefetched and never on screen yet
  };

  bool contains(FileId file) const noexcept { return entries_.count(file) != 0; }
  const Entry* find(FileId file) const noexcept;
  /// Replaces an entry of the same file (the caller releases the old one first).
  void put(DisplayCloud cloud, uint64_t bytes, double lastUsed, bool shown);
  std::optional<DisplayCloud> take(FileId file);
  /// Removes every entry; the caller releases their allocations.
  std::vector<DisplayCloud> takeAll();

  size_t size() const noexcept { return entries_.size(); }
  uint64_t bytes() const noexcept;
  const std::unordered_map<FileId, Entry>& entries() const noexcept { return entries_; }

 private:
  std::unordered_map<FileId, Entry> entries_;
};

/// A cached cloud as the eviction rules see it.
struct EvictionCandidate {
  FileId file = 0;
  uint64_t bytes = 0;
  double lastUsed = 0.0;
  int rank = -1;  // position in the prefetch order (0 = +1); -1 outside the prefetch window
};

struct EvictionPlan {
  std::vector<FileId> victims;  // in eviction order
  uint64_t bytes = 0;           // what evicting them frees
  bool enough = false;          // bytes >= what was needed
};

/// Which cached clouds to evict to free `bytesNeeded` (SPEC 8.4): first those
/// outside the prefetch window, least recently used first; then the window
/// from its lowest priority up (-2, +2, -1, +1). Window entries with
/// rank <= `keepRanksUpTo` are never chosen: a prefetch of rank r passes r, so
/// it never pushes out a cloud more likely to be needed than itself; a
/// request passes -1. Without enough, `victims` lists everything evictable.
EvictionPlan planEviction(std::vector<EvictionCandidate> candidates, uint64_t bytesNeeded, int keepRanksUpTo);

/// The files to prefetch around `current` in the navigation list (the
/// filtered list), best first: +1, -1, +2, -2, ... up to `reach`, where + is
/// `direction` (the last move; > 0 means down the list). The ends stop.
std::vector<FileId> prefetchOrder(const std::vector<FileId>& navigation, FileId current, int direction, int reach = 2);

}  // namespace pointloom::loading
