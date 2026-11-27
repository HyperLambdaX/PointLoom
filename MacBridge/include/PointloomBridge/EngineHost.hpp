#pragma once

// EngineHost owns everything behind one App window: the Metal backend (device,
// allocator, renderer) and the core Engine, and tears them down in the order
// required by SPEC 7.1. It is imported into Swift as a reference-counted class
// (SWIFT_SHARED_REFERENCE). The core's Engine itself carries no Swift
// annotations; PointloomBridge.apinotes imports it as an unmanaged reference
// whose lifetime is bounded by its EngineHost (docs/adr/ADR-019).

#include <swift/bridging>

#include <atomic>
#include <cstdint>

#include "pointloom/Facade.hpp"

namespace pointloom::mac {
class EngineHost;
struct MetalViewRenderer;
}  // namespace pointloom::mac

void PLEngineHostRetain(pointloom::mac::EngineHost* host) noexcept;
void PLEngineHostRelease(pointloom::mac::EngineHost* host) noexcept;

namespace pointloom::mac {

class SWIFT_SHARED_REFERENCE(PLEngineHostRetain, PLEngineHostRelease) EngineHost {
 public:
  /// Creates the Metal backend (when a device exists) and the Engine.
  /// Main thread only. Returns nullptr if the Engine cannot be created.
  static EngineHost* create(uint64_t physicalMemoryBytes) noexcept SWIFT_RETURNS_RETAINED;

  /// The Engine. Valid for as long as this host is alive; do not keep it
  /// beyond the host's lifetime.
  pointloom::Engine& engine() noexcept;

  /// False when no Metal device (or pipeline) is available; the Engine still works.
  bool hasMetal() const noexcept;

  // Diagnostics for tests.
  static uint64_t liveInstanceCount() noexcept;
  /// Number of times the last reference was dropped off the main thread and
  /// destruction was moved to the main thread.
  static uint64_t deferredDestructionCount() noexcept;
  /// Number of hosts destroyed on a thread other than the main thread (must stay 0).
  static uint64_t offMainDestructionCount() noexcept;

  struct Impl;

 private:
  EngineHost() = default;
  ~EngineHost();
  EngineHost(const EngineHost&) = delete;
  EngineHost& operator=(const EngineHost&) = delete;

  friend void ::PLEngineHostRetain(EngineHost* host) noexcept;
  friend void ::PLEngineHostRelease(EngineHost* host) noexcept;
  friend struct MetalViewRenderer;

  std::atomic<uint32_t> refCount_{1};
  Impl* impl_ = nullptr;
};

}  // namespace pointloom::mac
