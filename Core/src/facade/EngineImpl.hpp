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

/// The pivot marker fades out over this long after its hold (SPEC 8.7).
inline constexpr double kPivotMarkerFadeSeconds = 0.300;

/// What the camera does when a switched-to cloud appears (SPEC 8.7).
enum class SwitchCamera : uint8_t {
  Policy,    // ↑ / ↓, a click on a row, the first search result: Smart / Always Frame / Keep View
  KeepView,  // ⌘↑ / ⌘↓
  Fit,       // a double-click on a row
};

/// A double-click wins over a later plain selection of the same file.
constexpr SwitchCamera mergeSwitchCamera(SwitchCamera earlier, SwitchCamera later) noexcept {
  return earlier == SwitchCamera::Fit || later == SwitchCamera::Fit ? SwitchCamera::Fit : later;
}

/// A display cloud (RenderCloud in SPEC 8.2) together with where it came from.
struct DisplayCloud {
  enum class State : uint8_t { Publishing, Ready };
  FileId file = 0;      // 0 for the synthetic debug cloud
  uint64_t epoch = 0;   // workspace it belongs to
  AllocationId positions = 0;
  AllocationId intensity = 0;  // 0 when absent
  AllocationId rgba = 0;
  AllocationId label = 0;
  /// CPU view of the positions, for turning a pick id into coordinates. Valid
  /// while the allocation lives (shared memory, MemoryModel::Unified).
  const PackedPosition* positionData = nullptr;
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
  AllocationId intensity = 0;
  AllocationId rgba = 0;
  AllocationId label = 0;
  const PackedPosition* positionData = nullptr;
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

/// A pick window read back by the GPU backend.
struct PickReadbackEvent {
  PickReadback readback;
};

using CoreEvent = std::variant<GenerationFinished, AllocationPublishedEvent, AllocationReleasedEvent, ScanListed,
                               HeadersRead, LoadHeaderRead, LoadFinished, StatChecked, PickReadbackEvent>;

// ---- Engine implementation --------------------------------------------------

struct Engine::Impl final : BackendEventSink {
  explicit Impl(const EngineConfig& config);
  ~Impl() override;
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  // BackendEventSink (any thread)
  void allocationPublished(AllocationId id) noexcept override;
  void allocationReleased(AllocationId id, size_t bytes) noexcept override;
  /// deliverPickReadback() (any thread): enqueues only.
  void pickReadbackDelivered(PickReadback readback) noexcept;

  // Facade operations (main thread). These may throw; Engine wraps them.
  OpenResult openFolder(const char* utf8Path);
  OpenResult openFile(const char* utf8Path);
  void setQuery(const char* utf8);
  void selectFile(FileId id, bool fitActive);
  std::vector<FileRow> fileRows() const;
  void perform(Action action);
  void setPointSize(float pointSizePt);
  void setSwitchPolicy(SwitchPolicy policy);
  void setLabelPalette(LabelPalette palette);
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
  bool pickingPivot() const noexcept { return pickingPivot_; }
  bool pickPending() const noexcept { return pick_.has_value(); }
  bool awaitingAutoPick() const noexcept { return deferred_.has_value(); }
  void setSmartThreshold(double threshold) noexcept { smartThreshold_ = threshold; }

 private:
  enum class DragMode : uint8_t { None, Rotate, Pan };
  enum class PickPurpose : uint8_t {
    Click,         // P mode: the next click
    DoubleClick,   // a double-click in the viewport
    ScreenCenter,  // ⇧P
    Auto,          // the pivot was off screen when a rotation or zoom began
  };
  /// The ids one drawn cloud occupies in a pick pass.
  struct PickRange {
    uint32_t first = 0;
    uint64_t count = 0;
    AllocationId positions = 0;
    Vec3d origin;
    const PackedPosition* data = nullptr;
  };
  struct PendingPick {
    uint64_t id = 0;
    uint64_t viewRequestId = 0;
    PickPurpose purpose = PickPurpose::Click;
    bool center = false;  // ⌥: move the picked point to the screen centre
    int32_t xPx = 0;
    int32_t yPx = 0;
    uint32_t windowPx = 15;
    bool submitted = false;  // placed into a render snapshot
    std::vector<PickRange> ranges;
    Vec3d eye;      // camera when submitted (depth for ties)
    Vec3d forward;
  };
  /// Rotation and zoom of a gesture that began while the pivot was off screen,
  /// held back until the screen-centre pick answers (SPEC 8.7).
  struct DeferredMotion {
    double yaw = 0.0;
    double pitch = 0.0;
    double zoom = 1.0;
  };
  /// A mouse button that is down: a click until it moves more than 3 px.
  struct Press {
    bool active = false;
    bool left = true;
    DragMode mode = DragMode::None;
    double pendingDx = 0.0;  // movement before the drag threshold
    double pendingDy = 0.0;
    bool dragging = false;
    int32_t clickCount = 1;
  };
  /// ← or → held down (SPEC 8.5).
  struct ArrowHold {
    Key key = Key::Left;
    bool continuous = false;
    double lastAdvanceAt = 0.0;
  };
  struct CenterAnimation {
    Vec3d from;
    Vec3d to;
    double startAt = 0.0;
  };

  struct LoadJob {
    uint64_t id = 0;
    FileId file = 0;
    uint64_t epoch = 0;
    SwitchCamera camera = SwitchCamera::Policy;  // once shown
    bool decoding = false;   // false while the header is read first
    bool cancelled = false;  // superseded or Esc; the result is dropped
    bool retriedStale = false;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::shared_ptr<const io::PcdHeader> header;
    AllocationId positions = 0, intensity = 0, rgba = 0, label = 0;
    const PackedPosition* positionData = nullptr;
  };
  struct NextLoad {
    FileId file = 0;
    SwitchCamera camera = SwitchCamera::Policy;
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
  void navigate(FileId target, SwitchCamera camera, bool debounce = true);
  void step(int direction, SwitchCamera camera);
  void handleEvent(ScanListed& event);
  void handleEvent(HeadersRead& event);
  void handleEvent(StatChecked& event);

  // Loading (EngineLoading.cpp)
  void requestLoad(FileId file, SwitchCamera camera, bool reload);
  void startLoad(FileId file, SwitchCamera camera, bool reload);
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

  // View: camera commands, colour modes, snapshots (EngineView.cpp)
  /// Frames the active cloud (F / ⌥F). False when there is nothing to frame.
  bool fitActive(bool fullExtent);
  void resetView();
  double activeRadius() const noexcept;
  double panFallbackDepth() const noexcept;
  /// The clouds the next frame draws (single mode: the one on screen).
  std::vector<const DisplayCloud*> drawnClouds() const;
  bool hasDrawnPoints() const noexcept;
  ColorMode colorModeFor(const DisplayCloud& cloud) const noexcept;
  void choosePreferredColorMode(ColorMode mode);
  /// Camera when a switched-to cloud appears: Reset View for the first cloud,
  /// otherwise the switch's intent and policy (SPEC 8.7). `previous*` describe
  /// the cloud that was on screen until now (none when `hadPrevious` is false).
  void applySwitchCamera(SwitchCamera camera, bool hadPrevious, FileId previousFile, const Bounds3d& previousBounds);
  void setPivot(Vec3d pivot, PivotSource source);
  void startCenterAnimation();
  /// Finishes animations at once, before the camera is changed otherwise.
  void settleCamera();
  /// Advances clock-driven motion (centring, held ← / →) to `t`.
  void advanceAnimations(double t);
  void showPivotMarker();
  float pivotMarkerAlpha(double t) const noexcept;

  // Input (EngineInput.cpp)
  bool handleArrowKey(const KeyEvent& event, Focus focus);
  void stopArrowHold() noexcept;
  /// A rotation or zoom gesture begins: auto-pick first when the pivot is off screen.
  void beginRotateOrZoom();
  void applyRotation(double dYaw, double dPitch);
  void applyZoom(double scale);
  void applyPan(double dxPx, double dyPx);
  void applyDrag(double dxPx, double dyPx);

  // Picking (EnginePicking.cpp)
  void requestPick(PickPurpose purpose, int32_t xPx, int32_t yPx, bool center);
  /// Puts the pending pick into the frame being built.
  void submitPick(RenderSceneSnapshot& snap);
  void handleEvent(PickReadbackEvent& event);
  /// Drops the pending pick; an auto-pick falls back to a point on the view line.
  void abandonPick() noexcept;
  void finishPick(const PendingPick& pick, const Vec3d* point);
  void resolveAutoPick(const Vec3d* point);
  /// SPEC 8.7 levels 3-4: a point on the view line at the distance of the
  /// visible cloud's robust centre (when it is in view), else of the old pivot.
  Vec3d autoPickFallback() const noexcept;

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
  SwitchCamera debounceCamera_ = SwitchCamera::Policy;
  double lastSwitchAt_ = -1.0e9;
  double switchedAt_ = 0.0;  // for PerfInfo::lastLoadMs
  uint64_t nextJobId_ = 1;
  bool firstInWorkspace_ = true;
  bool cancelledStatus_ = false;
  FileId failedFile_ = 0;
  FileError failure_ = FileError::None;
  std::optional<DisplayCloud> publishing_;
  std::unordered_set<AllocationId> unpublished_;
  SwitchCamera publishingCamera_ = SwitchCamera::Policy;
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
  Press press_;
  bool interacting_ = false;
  int32_t memoryPressure_ = 0;
  bool leftHeld_ = false;
  bool rightHeld_ = false;
  std::optional<ArrowHold> hold_;
  double lastScrollAt_ = -1.0e9;
  double lastMagnifyAt_ = -1.0e9;
  std::optional<CenterAnimation> centering_;
  double markerHoldUntil_ = -1.0e9;  // the pivot marker is fully visible until then
  bool markerFading_ = false;
  SwitchPolicy switchPolicy_ = SwitchPolicy::Smart;
  double smartThreshold_ = camera::kDefaultSmartThreshold;

  // Picking
  bool pickingPivot_ = false;
  std::optional<PendingPick> pick_;
  uint64_t nextPickId_ = 1;
  std::optional<DeferredMotion> deferred_;

  // Presentation state
  /// The mode the user chose; each cloud falls back when it lacks the
  /// attribute (SPEC 8.6). RGB first, so a file with colours shows them.
  ColorMode preferredColorMode_ = ColorMode::Rgb;
  LabelPalette labelPalette_ = LabelPalette::Categorical;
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
