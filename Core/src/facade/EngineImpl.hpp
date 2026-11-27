#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <variant>

#include "data/SyntheticCloud.hpp"
#include "pointloom/Clock.hpp"
#include "pointloom/Facade.hpp"
#include "pointloom/backend/EngineBackend.hpp"
#include "pointloom/backend/GpuAllocator.hpp"
#include "pointloom/backend/RenderScene.hpp"
#include "pointloom/camera/Camera.hpp"
#include "runtime/EventQueue.hpp"
#include "runtime/Notifier.hpp"
#include "runtime/TaskRunner.hpp"
#include "runtime/TimerQueue.hpp"

namespace pointloom {

/// A display cloud (RenderCloud in SPEC 8.2): origin, local float positions in
/// a GPU allocation, and statistics. M0 only produces synthetic clouds.
struct DisplayCloud {
  enum class State : uint8_t { Publishing, Ready };
  AllocationId positions = 0;
  uint64_t pointCount = 0;
  CloudStats stats;
  double generateMs = 0.0;
  State state = State::Publishing;
};

// ---- Events produced off the main thread ----------------------------------

struct GenerationFinished {
  uint64_t workspaceEpoch = 0;
  uint64_t viewRequestId = 0;
  AllocationId positions = 0;
  uint64_t pointCount = 0;
  bool cancelled = false;
  std::optional<CloudStats> stats;
  double elapsedMs = 0.0;
};

struct AllocationPublishedEvent {
  AllocationId id = 0;
};

struct AllocationReleasedEvent {
  AllocationId id = 0;
  size_t bytes = 0;
};

using CoreEvent = std::variant<GenerationFinished, AllocationPublishedEvent, AllocationReleasedEvent>;

// ---- Engine implementation --------------------------------------------------

struct Engine::Impl final : BackendEventSink {
  explicit Impl(const EngineConfig& config);
  ~Impl() override;
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  // BackendEventSink (any thread)
  void allocationPublished(AllocationId id) noexcept override;
  void allocationReleased(AllocationId id, size_t bytes) noexcept override;

  // Facade operations (main thread). These may throw; Engine wraps them.
  void perform(Action action);
  void debugLoadSyntheticCloud(uint32_t pointCount);
  void setViewport(uint32_t widthPx, uint32_t heightPx, float backingScale);
  bool handleKey(const KeyEvent& event, Focus focus);
  void handlePointer(const PointerEvent& event);
  void releaseAllInputs() noexcept;
  bool wantsContinuousRedraw() const noexcept;
  double nextDeadline() const noexcept;
  void onMemoryPressure(int32_t level) noexcept;
  void setEventCallback(EventCallback callback, void* context) noexcept;
  void processPendingEvents();
  UiSnapshot snapshot() const;
  RenderSceneSnapshot buildRenderSnapshot();
  void shutdown() noexcept;

  /// Records an error caught at the boundary. Never throws or allocates.
  void reportError(ErrorCode code) noexcept;
  /// Runs after every Facade call: emits a coalesced NeedsRedraw if requested.
  void afterCall() noexcept;

  // Exposed for tests.
  const CameraState& camera() const noexcept { return camera_; }
  CameraState& mutableCamera() noexcept { return camera_; }
  const Viewport& viewport() const noexcept { return viewport_; }
  bool interacting() const noexcept { return interacting_; }
  uint64_t viewRequestId() const noexcept { return viewRequestId_; }
  size_t queuedEventCount() const { return events_.size(); }
  const DisplayCloud* displayedCloud() const noexcept { return displayed_ ? &*displayed_ : nullptr; }

 private:
  enum class DragMode : uint8_t { None, Rotate, Pan };

  double now() const noexcept { return clock_->nowSeconds(); }
  void markUiChanged() noexcept { ++uiRevision_; }
  void requestRedraw() noexcept { redrawRequested_ = true; }
  void raiseToast(ToastKind kind) noexcept;
  void noteInteraction() noexcept;

  Allocation allocateTracked(size_t bytes, AllocationKind kind);
  void releaseTracked(AllocationId id) noexcept;

  void handleEvent(GenerationFinished& event);
  void handleEvent(const AllocationPublishedEvent& event);
  void handleEvent(const AllocationReleasedEvent& event);
  void onTimer(TimerKind kind);

  void fitActive(bool fullExtent);
  void resetView();
  double activeRadius() const noexcept;
  double panFallbackDepth() const noexcept;

  // Configuration and services
  std::unique_ptr<SteadyClock> ownedClock_;
  const Clock* clock_ = nullptr;
  std::unique_ptr<HeapAllocator> ownedAllocator_;
  GpuAllocator* allocator_ = nullptr;
  uint64_t memoryBudgetBytes_ = 0;

  Notifier notifier_;
  EventQueue<CoreEvent> events_;
  TimerQueue timers_;
  std::unique_ptr<TaskRunner> tasks_;

  // Versioning (SPEC 8.3)
  uint64_t workspaceEpoch_ = 0;
  uint64_t viewRequestId_ = 0;

  // Loading / display
  std::shared_ptr<std::atomic<bool>> activeJobCancel_;
  bool loading_ = false;
  std::optional<DisplayCloud> publishing_;
  std::optional<DisplayCloud> displayed_;
  std::unordered_map<AllocationId, size_t> liveAllocations_;
  std::unordered_map<AllocationId, size_t> releasingAllocations_;

  // Camera and input
  CameraState camera_;
  Viewport viewport_;
  DragMode drag_ = DragMode::None;
  bool interacting_ = false;
  int32_t memoryPressure_ = 0;

  // Presentation state
  ColorMode colorMode_ = ColorMode::Height;
  float pointSizePt_ = 2.0f;
  uint64_t frameId_ = 0;
  uint64_t lastFramePoints_ = 0;

  // UI snapshot bookkeeping
  uint64_t uiRevision_ = 1;
  Toast toast_;
  uint64_t toastSerial_ = 0;
  ErrorCode lastError_ = ErrorCode::None;
  uint64_t errorSerial_ = 0;
  bool redrawRequested_ = false;
  bool shutDown_ = false;
};

}  // namespace pointloom
