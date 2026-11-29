#include "pointloom/metal/MetalAllocator.hpp"

#include <algorithm>
#include <new>

namespace pointloom::metal {

MetalAllocator::MetalAllocator(MTL::Device* device) : device_(NS::RetainPtr(device)) {}

MetalAllocator::~MetalAllocator() {
  std::lock_guard<std::mutex> lock(mutex_);
  pending_.clear();
  live_.clear();
}

Allocation MetalAllocator::allocate(size_t bytes, AllocationKind /*kind*/) {
  const size_t length = std::max<size_t>(bytes, 16);
  if (length > device_->maxBufferLength()) throw std::bad_alloc();
  // Default (cached) CPU mode, never write-combined: the decoder reads the
  // buffers back while compacting and computing statistics (ADR-021), and
  // CPU reads from write-combined memory are very slow.
  NS::SharedPtr<MTL::Buffer> buffer = NS::TransferPtr(
      device_->newBuffer(length, MTL::ResourceStorageModeShared | MTL::ResourceCPUCacheModeDefaultCache));
  if (!buffer) throw std::bad_alloc();

  std::lock_guard<std::mutex> lock(mutex_);
  const AllocationId id = nextId_++;
  void* cpu = buffer->contents();
  live_.emplace(id, Entry{std::move(buffer), bytes});
  liveBytes_ += bytes;
  return Allocation{id, cpu, bytes};
}

void MetalAllocator::publish(AllocationId id) {
  // Shared storage on unified memory: CPU writes are visible to the GPU once
  // the writer's results reached the main thread (the event queue's mutex
  // orders them), so publishing completes immediately. A discrete-GPU backend
  // would start a staging upload here instead.
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = live_.find(id);
  if (it == live_.end()) return;
  it->second.published = true;
  if (sink_ != nullptr) sink_->allocationPublished(id);
}

void MetalAllocator::release(AllocationId id) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = live_.find(id);
  if (it == live_.end()) return;
  const size_t bytes = it->second.bytes;
  liveBytes_ -= bytes;
  if (!it->second.published) {
    // Never handed to the GPU (a cancelled load, buffers replaced by smaller
    // ones before publishing): no frame can use it, free it now.
    live_.erase(it);
    if (sink_ != nullptr) sink_->allocationReleased(id, bytes);
    return;
  }
  pending_.push_back(PendingRelease{id, std::move(it->second.buffer), bytes, lastBegunSerial_});
  live_.erase(it);
  collectLocked();
}

void MetalAllocator::setEventSink(BackendEventSink* sink) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  sink_ = sink;
}

MTL::Buffer* MetalAllocator::buffer(AllocationId id) const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = live_.find(id);
  return it == live_.end() ? nullptr : it->second.buffer.get();
}

uint64_t MetalAllocator::beginFrame() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return ++lastBegunSerial_;
}

void MetalAllocator::frameCompleted(uint64_t serial) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  completedSerial_ = std::max(completedSerial_, serial);
  ++completedFrameCount_;
  collectLocked();
  // Notify while holding the lock: once the waiter wakes and destroys this
  // allocator, this thread no longer touches it.
  framesDone_.notify_all();
}

void MetalAllocator::waitForAllFrames() noexcept {
  std::unique_lock<std::mutex> lock(mutex_);
  framesDone_.wait(lock, [this] { return completedFrameCount_ >= lastBegunSerial_; });
  completedSerial_ = std::max(completedSerial_, lastBegunSerial_);
  collectLocked();
}

size_t MetalAllocator::liveBytes() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return liveBytes_;
}

size_t MetalAllocator::pendingReleaseCount() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return pending_.size();
}

void MetalAllocator::collectLocked() noexcept {
  auto keep = std::stable_partition(pending_.begin(), pending_.end(), [this](const PendingRelease& p) {
    return p.lastUseSerial > completedSerial_;
  });
  for (auto it = keep; it != pending_.end(); ++it) {
    if (sink_ != nullptr) sink_->allocationReleased(it->id, it->bytes);
  }
  pending_.erase(keep, pending_.end());  // drops the buffers
}

}  // namespace pointloom::metal
