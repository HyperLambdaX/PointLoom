#include <cstdlib>
#include <new>

#include "pointloom/backend/GpuAllocator.hpp"

namespace pointloom {
namespace {
constexpr size_t kAlignment = 16;
}

HeapAllocator::~HeapAllocator() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& [id, block] : blocks_) std::free(block.ptr);
  blocks_.clear();
}

Allocation HeapAllocator::allocate(size_t bytes, AllocationKind /*kind*/) {
  const size_t rounded = (bytes + kAlignment - 1) / kAlignment * kAlignment;
  if (rounded < bytes) throw std::bad_alloc();
  void* ptr = std::aligned_alloc(kAlignment, rounded == 0 ? kAlignment : rounded);
  if (ptr == nullptr) throw std::bad_alloc();

  std::lock_guard<std::mutex> lock(mutex_);
  const AllocationId id = nextId_++;
  try {
    blocks_.emplace(id, Block{ptr, bytes});
  } catch (...) {
    std::free(ptr);
    throw;
  }
  liveBytes_ += bytes;
  return Allocation{id, ptr, bytes};
}

void HeapAllocator::publish(AllocationId id) {
  BackendEventSink* sink = nullptr;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (blocks_.find(id) == blocks_.end()) return;
    sink = sink_;
    // Plain memory is visible immediately; still report through the sink so the
    // core's state machine always passes through "publishing".
    if (sink != nullptr) sink->allocationPublished(id);
  }
}

void HeapAllocator::release(AllocationId id) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = blocks_.find(id);
  if (it == blocks_.end()) return;
  const size_t bytes = it->second.bytes;
  std::free(it->second.ptr);
  blocks_.erase(it);
  liveBytes_ -= bytes;
  if (sink_ != nullptr) sink_->allocationReleased(id, bytes);
}

void HeapAllocator::setEventSink(BackendEventSink* sink) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  sink_ = sink;
}

size_t HeapAllocator::liveBytes() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return liveBytes_;
}

size_t HeapAllocator::liveCount() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return blocks_.size();
}

const void* HeapAllocator::data(AllocationId id) const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = blocks_.find(id);
  return it == blocks_.end() ? nullptr : it->second.ptr;
}

}  // namespace pointloom
