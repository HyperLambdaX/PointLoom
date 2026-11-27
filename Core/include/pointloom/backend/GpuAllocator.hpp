#pragma once

// Core <-> GPU backend memory interface (SPEC 7.3, ADR-012). C++ only; the
// Facade's simple-type rules do not apply here. No GPU types appear in the core.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace pointloom {

/// Identifies one allocation. 0 means "none".
using AllocationId = uint64_t;

enum class AllocationKind : uint8_t { Positions, Intensity, Rgba, Label, Scratch };

/// Unified: CPU and GPU share one allocation, counted once (Apple Silicon).
/// Discrete: CPU memory, VRAM and upload staging are accounted separately.
enum class MemoryModel : uint8_t { Unified, Discrete };

struct Allocation {
  AllocationId id = 0;
  void* cpuPtr = nullptr;  // CPU-writable until publish()
  size_t bytes = 0;
};

/// Implemented by the core. Thread-safe: backends may call it from any thread
/// (for example a Metal completion handler). Implementations only enqueue.
class BackendEventSink {
 public:
  virtual ~BackendEventSink() = default;
  /// The GPU may now read the allocation (CPU writes are complete and visible).
  virtual void allocationPublished(AllocationId id) noexcept = 0;
  /// The memory was actually freed (the GPU no longer uses it).
  virtual void allocationReleased(AllocationId id, size_t bytes) noexcept = 0;
};

/// Implemented by GPU backends; the core also has a plain-memory default.
/// allocate/publish/release are called on the main thread only.
class GpuAllocator {
 public:
  virtual ~GpuAllocator() = default;
  /// Returns CPU-writable memory (16-byte aligned). Throws std::bad_alloc on failure.
  virtual Allocation allocate(size_t bytes, AllocationKind kind) = 0;
  /// Called after the CPU finished writing; completion is reported through the sink.
  virtual void publish(AllocationId id) = 0;
  /// Deferred: the memory is freed once the GPU no longer uses it.
  virtual void release(AllocationId id) = 0;
  virtual MemoryModel memoryModel() const noexcept = 0;
  /// The core installs its sink when an Engine is created and clears it
  /// (nullptr) during shutdown. After setEventSink(nullptr) returns, the
  /// previous sink is never called again.
  virtual void setEventSink(BackendEventSink* sink) noexcept = 0;
};

/// Plain heap memory. Used when no GPU backend is present (tests, cloudinfo).
/// publish() and release() complete immediately.
class HeapAllocator final : public GpuAllocator {
 public:
  HeapAllocator() = default;
  ~HeapAllocator() override;
  HeapAllocator(const HeapAllocator&) = delete;
  HeapAllocator& operator=(const HeapAllocator&) = delete;

  Allocation allocate(size_t bytes, AllocationKind kind) override;
  void publish(AllocationId id) override;
  void release(AllocationId id) override;
  MemoryModel memoryModel() const noexcept override { return MemoryModel::Unified; }
  void setEventSink(BackendEventSink* sink) noexcept override;

  /// Bytes currently allocated (for tests and accounting).
  size_t liveBytes() const noexcept;
  size_t liveCount() const noexcept;
  const void* data(AllocationId id) const noexcept;

 private:
  struct Block {
    void* ptr = nullptr;
    size_t bytes = 0;
  };
  mutable std::mutex mutex_;
  std::unordered_map<AllocationId, Block> blocks_;
  AllocationId nextId_ = 1;
  size_t liveBytes_ = 0;
  BackendEventSink* sink_ = nullptr;
};

}  // namespace pointloom
