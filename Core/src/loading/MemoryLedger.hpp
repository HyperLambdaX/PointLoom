#pragma once

// Accounting for the peak memory budget (SPEC 8.4). Main thread only.
//
//   used      = live allocator memory
//             + memory handed back to the allocator that the GPU may still use
//             + CPU memory held by display clouds (index maps)
//   reserved  = what running decodes may still need on top of their output
//               buffers (read chunks, LZF buffers, statistics samples)
//   committed = used + reserved; it never exceeds the budget once a decode starts.
//
// A decode reserves its whole estimated peak before it starts; its output
// buffers are then allocated and the reservation keeps only the rest.

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "pointloom/backend/GpuAllocator.hpp"

namespace pointloom::loading {

class MemoryLedger {
 public:
  void setBudget(uint64_t bytes) noexcept { budget_ = bytes; }
  uint64_t budget() const noexcept { return budget_; }

  // Allocator memory, by allocation.
  void allocated(AllocationId id, uint64_t bytes);
  /// Handed back to the allocator; still counted until freed() (SPEC 7.3:
  /// the GPU may be drawing with it).
  void releasing(AllocationId id);
  void freed(AllocationId id) noexcept;
  bool isLive(AllocationId id) const noexcept { return live_.count(id) != 0; }
  /// Bytes of a live or releasing allocation; 0 if unknown.
  uint64_t bytesOf(AllocationId id) const noexcept;

  // CPU memory owned by a display cloud (its index map), by owner key.
  void charge(uint64_t key, uint64_t bytes);
  void discharge(uint64_t key) noexcept;
  uint64_t chargeOf(uint64_t key) const noexcept;

  // A decode's temporaries, by job.
  void reserve(uint64_t key, uint64_t bytes);
  void unreserve(uint64_t key) noexcept;
  uint64_t reservationOf(uint64_t key) const noexcept;

  uint64_t liveBytes() const noexcept { return liveBytes_; }
  uint64_t releasingBytes() const noexcept { return releasingBytes_; }
  uint64_t chargedBytes() const noexcept { return chargedBytes_; }
  uint64_t reservedBytes() const noexcept { return reservedBytes_; }
  uint64_t usedBytes() const noexcept { return liveBytes_ + releasingBytes_ + chargedBytes_; }
  uint64_t committedBytes() const noexcept { return usedBytes() + reservedBytes_; }
  size_t liveCount() const noexcept { return live_.size(); }
  size_t releasingCount() const noexcept { return releasing_.size(); }
  /// Ids of the live allocations (shutdown returns them all). Never throws:
  /// empty if it cannot allocate.
  std::vector<AllocationId> liveIds() const noexcept;

  /// Forgets everything (shutdown).
  void clear() noexcept;

 private:
  uint64_t budget_ = 0;
  std::unordered_map<AllocationId, uint64_t> live_;
  std::unordered_map<AllocationId, uint64_t> releasing_;
  std::unordered_map<uint64_t, uint64_t> charges_;
  std::unordered_map<uint64_t, uint64_t> reservations_;
  uint64_t liveBytes_ = 0;
  uint64_t releasingBytes_ = 0;
  uint64_t chargedBytes_ = 0;
  uint64_t reservedBytes_ = 0;
};

}  // namespace pointloom::loading
