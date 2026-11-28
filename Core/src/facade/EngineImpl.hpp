#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "data/CloudStats.hpp"
#include "data/IndexMap.hpp"
#include "data/SyntheticCloud.hpp"
#include "io/PcdDecoder.hpp"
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
#include "workspace/Scanner.hpp"
#include "workspace/Workspace.hpp"

namespace pointloom {

/// A display cloud (RenderCloud in SPEC 8.2) together with where it came from.
struct DisplayCloud {
  enum class State : uint8_t { Publishing, Ready };
  FileId file = 0;      // 0 for the synthetic debug cloud
  uint64_t epoch = 0;   // workspace it belongs to
  AllocationId positions = 0;
  AllocationId intensity = 0;  // 0 when absent
  AllocationId rgba = 0;
  AllocationId label = 0;
  uint64_t pointCount = 0;
  CloudStats stats;
  IndexMap indexMap;
  io::FileRevision revision;  // of the file when it was decoded
  double generateMs = 0.0;    // decoding (or generating) time
  State state = State::Publishing;

  std::vector<AllocationId> allocations() const;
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

/// A batch of the folder listing (scan or Reload Folder).
struct ScanListed {
  uint64_t epoch = 0;
  uint64_t scanId = 0;
  bool refresh = false;
  bool done = false;
  bool complete = true;
  std::vector<workspace::ListedFile> files;
};

/// Headers read for the file list.
struct HeadersRead {
  uint64_t epoch = 0;
  std::vector<workspace::HeaderReadResult> results;
};

/// First step of a load: the header, read again right before decoding.
struct LoadHeaderRead {
  uint64_t jobId = 0;
  workspace::HeaderReadResult result;
};

struct LoadFinished {
  uint64_t jobId = 0;
  io::DecodeResult result;
};

/// Change detection for the file on screen (SPEC 8.3).
struct StatChecked {
  uint64_t epoch = 0;
  FileId file = 0;
  bool fromReload = false;
  io::FileRevision revision;
  io::ReadError error;
};

using CoreEvent = std::variant<GenerationFinished, AllocationPublishedEvent, AllocationReleasedEvent, ScanListed,
                               HeadersRead, LoadHeaderRead, LoadFinished, StatChecked>;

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
  OpenResult openFolder(const char* utf8Path);
  OpenResult openFile(const char* utf8Path);
  void setQuery(const char* utf8);
  void selectFile(FileId id, bool fitActive);
  std::vector<FileRow> fileRows() const;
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
  uint64_t workspaceEpoch() const noexcept { return workspaceEpoch_; }
  size_t queuedEventCount() const { return events_.size(); }
  const DisplayCloud* displayedCloud() const noexcept { return displayed_ ? &*displayed_ : nullptr; }
  const workspace::Workspace& workspace() const noexcept { return workspace_; }
  FileId selectedFile() const noexcept { return selected_; }
  FileId requestedFile() const noexcept { return requested_; }
  bool loadInFlight() const noexcept { return job_.has_value(); }
  size_t liveAllocationCount() const noexcept { return liveAllocations_.size(); }

 private:
  enum class DragMode : uint8_t { None, Rotate, Pan };

  struct LoadJob {
    uint64_t id = 0;
    FileId file = 0;
    uint64_t epoch = 0;
    bool fitAfter = false;   // double-click: Fit Active once shown
    bool decoding = false;   // false while the header is read first
    bool cancelled = false;  // superseded or Esc; the result is dropped
    bool retriedStale = false;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::shared_ptr<const io::PcdHeader> header;
    AllocationId positions = 0, intensity = 0, rgba = 0, label = 0;
  };
  struct NextLoad {
    FileId file = 0;
    bool fit = false;
    bool reload = false;
  };
  /// Browse Enclosing Folder keeps the cloud on screen while the folder is scanned.
  struct Carry {
    std::string relativePath;
    std::optional<DisplayCloud> cloud;
  };

  double now() const noexcept { return clock_->nowSeconds(); }
  void markUiChanged() noexcept { ++uiRevision_; }
  void requestRedraw() noexcept { redrawRequested_ = true; }
  void raiseToast(ToastKind kind) noexcept;
  void noteInteraction() noexcept;

  Allocation allocateTracked(size_t bytes, AllocationKind kind);
  void releaseTracked(AllocationId id) noexcept;
  void releaseCloud(DisplayCloud& cloud) noexcept;

  // Workspace (EngineWorkspace.cpp)
  /// Replaces the workspace (SPEC 8.3). `keepDisplayed` keeps the cloud on
  /// screen (dimmed) until its replacement is ready (debug synthetic clouds).
  void beginWorkspace(WorkspaceKind kind, const std::filesystem::path& root, bool keepDisplayed = false);
  void startWalk(bool refresh);
  void scheduleHeaderReads(const std::vector<FileId>& ids);
  void applyRefresh(const std::vector<workspace::ListedFile>& listing);
  void adoptCarry();
  void finishCarry();
  void browseEnclosingFolder();
  void reloadFolder();
  /// Selects `target` (SPEC 8.3 navigate). User switches are debounced;
  /// switches the engine makes itself (first file, replacement after a
  /// refresh) load at once.
  void navigate(FileId target, bool fitActive, bool debounce = true);
  void step(int direction);
  void handleEvent(ScanListed& event);
  void handleEvent(HeadersRead& event);
  void handleEvent(StatChecked& event);

  // Loading (EngineLoading.cpp)
  void requestLoad(FileId file, bool fit, bool reload);
  void startLoad(FileId file, bool fit, bool reload);
  void startHeaderPhase(LoadJob job);
  void startDecode();
  void startNext();
  void cancelJob() noexcept;
  bool cancelLoad();
  void dropLoadRequests() noexcept;
  void releaseJobAllocations(LoadJob& job) noexcept;
  void failRequest(FileId file, FileError error);
  void finishPublish();
  void startStatCheck(FileId file, bool fromReload);
  void handleEvent(LoadHeaderRead& event);
  void handleEvent(LoadFinished& event);

  // Synthetic debug cloud, backend events and timers (EngineImpl.cpp)
  void handleEvent(GenerationFinished& event);
  void handleEvent(const AllocationPublishedEvent& event);
  void handleEvent(const AllocationReleasedEvent& event);
  void onTimer(TimerKind kind);
  bool canPerform(Action action) const noexcept;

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
  std::unique_ptr<TaskRunner> ownedDecode_;
  std::unique_ptr<TaskRunner> ownedIo_;
  TaskExecutor* decode_ = nullptr;
  TaskExecutor* io_ = nullptr;

  // Versioning (SPEC 8.3)
  uint64_t workspaceEpoch_ = 0;
  uint64_t viewRequestId_ = 0;

  // Workspace
  workspace::Workspace workspace_;
  uint64_t scanId_ = 0;
  std::shared_ptr<std::atomic<bool>> scanCancel_;
  bool walking_ = false;
  bool autoSelectAfterWalk_ = false;
  std::vector<workspace::ListedFile> refreshListing_;
  uint32_t pendingHeaderReads_ = 0;
  std::optional<Carry> carry_;

  // Selection and loading: at most one decode at a time, at most two clouds
  // (the one on screen and the one requested), no cache (M2).
  FileId selected_ = 0;
  FileId requested_ = 0;
  std::optional<LoadJob> job_;
  std::optional<NextLoad> next_;
  FileId debounceFile_ = 0;
  bool debounceFit_ = false;
  double lastSwitchAt_ = -1.0e9;
  double switchedAt_ = 0.0;  // for PerfInfo::lastLoadMs
  uint64_t nextJobId_ = 1;
  bool firstInWorkspace_ = true;
  bool cancelledStatus_ = false;
  FileId failedFile_ = 0;
  FileError failure_ = FileError::None;
  std::optional<DisplayCloud> publishing_;
  std::unordered_set<AllocationId> unpublished_;
  bool publishingFit_ = false;
  std::optional<DisplayCloud> displayed_;
  std::unordered_map<AllocationId, size_t> liveAllocations_;
  std::unordered_map<AllocationId, size_t> releasingAllocations_;
  std::shared_ptr<std::atomic<bool>> syntheticCancel_;
  bool syntheticLoading_ = false;
  double lastLoadMs_ = 0.0;
  double lastDecodeMs_ = 0.0;

  // Camera and input
  CameraState camera_;
  Viewport viewport_;
  DragMode drag_ = DragMode::None;
  bool interacting_ = false;
  int32_t memoryPressure_ = 0;

  // Presentation state
  ColorMode colorMode_ = ColorMode::Height;
  float pointSizePt_ = 2.0f;
  bool hudVisible_ = true;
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

/// Maps a reader error to the code the App shows.
FileError toFileError(const io::ReadError& error) noexcept;

}  // namespace pointloom
