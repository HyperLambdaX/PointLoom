#include "loading/MemoryLedger.hpp"

namespace pointloom::loading {
namespace {

template <class Map>
uint64_t take(Map& map, typename Map::key_type key) noexcept {
  auto it = map.find(key);
  if (it == map.end()) return 0;
  const uint64_t bytes = it->second;
  map.erase(it);
  return bytes;
}

template <class Map>
uint64_t lookup(const Map& map, typename Map::key_type key) noexcept {
  auto it = map.find(key);
  return it == map.end() ? 0 : it->second;
}

}  // namespace

void MemoryLedger::allocated(AllocationId id, uint64_t bytes) {
  if (id == 0) return;
  live_.emplace(id, bytes);
  liveBytes_ += bytes;
}

void MemoryLedger::releasing(AllocationId id) {
  auto it = live_.find(id);
  if (it == live_.end()) return;
  const uint64_t bytes = it->second;
  releasing_.emplace(id, bytes);  // may throw; the entry stays live then
  live_.erase(it);
  liveBytes_ -= bytes;
  releasingBytes_ += bytes;
}

void MemoryLedger::freed(AllocationId id) noexcept {
  if (releasing_.count(id) != 0) {
    releasingBytes_ -= take(releasing_, id);
  } else {
    liveBytes_ -= take(live_, id);  // freed without being released first (shutdown)
  }
}

uint64_t MemoryLedger::bytesOf(AllocationId id) const noexcept {
  const uint64_t live = lookup(live_, id);
  return live != 0 ? live : lookup(releasing_, id);
}

void MemoryLedger::charge(uint64_t key, uint64_t bytes) {
  chargedBytes_ -= take(charges_, key);
  charges_.emplace(key, bytes);
  chargedBytes_ += bytes;
}

void MemoryLedger::discharge(uint64_t key) noexcept { chargedBytes_ -= take(charges_, key); }

uint64_t MemoryLedger::chargeOf(uint64_t key) const noexcept { return lookup(charges_, key); }

void MemoryLedger::reserve(uint64_t key, uint64_t bytes) {
  reservedBytes_ -= take(reservations_, key);
  reservations_.emplace(key, bytes);
  reservedBytes_ += bytes;
}

void MemoryLedger::unreserve(uint64_t key) noexcept { reservedBytes_ -= take(reservations_, key); }

uint64_t MemoryLedger::reservationOf(uint64_t key) const noexcept { return lookup(reservations_, key); }

std::vector<AllocationId> MemoryLedger::liveIds() const noexcept {
  std::vector<AllocationId> ids;
  try {
    ids.reserve(live_.size());
    for (const auto& [id, bytes] : live_) ids.push_back(id);
  } catch (...) {
    ids.clear();
  }
  return ids;
}

void MemoryLedger::clear() noexcept {
  live_.clear();
  releasing_.clear();
  charges_.clear();
  reservations_.clear();
  liveBytes_ = releasingBytes_ = chargedBytes_ = reservedBytes_ = 0;
}

}  // namespace pointloom::loading
