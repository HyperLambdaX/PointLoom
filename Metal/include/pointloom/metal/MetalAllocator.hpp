#pragma once

// GpuAllocator backed by shared-storage MTLBuffers (SPEC 7.3). On Apple
// Silicon the decoder writes straight into GPU-visible memory, so publish()
// completes immediately; release() is deferred until every frame that may
// still read the buffer has completed on the GPU. A buffer that was never
// published was never in a frame, so its release is immediate.

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "pointloom/backend/GpuAllocator.hpp"

namespace pointloom::metal {

class MetalAllocator final : public GpuAllocator {
 public:
  explicit MetalAllocator(MTL::Device* device);
  /// The GPU must be idle (see waitForAllFrames()) before destruction.
  ~MetalAllocator() override;
  MetalAllocator(const MetalAllocator&) = delete;
  MetalAllocator& operator=(const MetalAllocator&) = delete;

  // GpuAllocator (main thread)
  Allocation allocate(size_t bytes, AllocationKind kind) override;
  void publish(AllocationId id) override;
  void release(AllocationId id) override;
  MemoryModel memoryModel() const noexcept override { return MemoryModel::Unified; }
  void setEventSink(BackendEventSink* sink) noexcept override;

  // Backend side
  /// Buffer for a live allocation, or nullptr (main thread, while encoding).
  MTL::Buffer* buffer(AllocationId id) const noexcept;
  /// Starts a frame that may reference live buffers; returns its serial (main thread).
  uint64_t beginFrame() noexcept;
  /// Reports that the frame with `serial` finished on the GPU, or was never
  /// committed. Called from Metal's completion thread or the main thread.
  void frameCompleted(uint64_t serial) noexcept;
  /// Blocks until every begun frame has completed, then frees deferred releases.
  void waitForAllFrames() noexcept;

  size_t liveBytes() const noexcept;
  size_t pendingReleaseCount() const noexcept;

 private:
  struct Entry {
    NS::SharedPtr<MTL::Buffer> buffer;
    size_t bytes = 0;
    bool published = false;  // a frame may have used it
  };
  struct PendingRelease {
    AllocationId id = 0;
    NS::SharedPtr<MTL::Buffer> buffer;
    size_t bytes = 0;
    uint64_t lastUseSerial = 0;
  };

  void collectLocked() noexcept;

  NS::SharedPtr<MTL::Device> device_;
  mutable std::mutex mutex_;
  std::condition_variable framesDone_;
  std::unordered_map<AllocationId, Entry> live_;
  std::vector<PendingRelease> pending_;
  AllocationId nextId_ = 1;
  uint64_t lastBegunSerial_ = 0;
  uint64_t completedSerial_ = 0;    // highest completed serial
  uint64_t completedFrameCount_ = 0;
  size_t liveBytes_ = 0;
  BackendEventSink* sink_ = nullptr;
};

}  // namespace pointloom::metal
