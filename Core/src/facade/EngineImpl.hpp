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
#include "data/Dataset.hpp"
#include "data/IndexMap.hpp"
#include "data/SyntheticCloud.hpp"
#include "io/CloudDecoder.hpp"
#include "loading/CloudCache.hpp"
#include "loading/DisplayCloud.hpp"
#include "loading/MemoryLedger.hpp"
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
/// Every point is drawn again this long after the camera stopped changing,
/// or after a file switch put a new cloud on screen (SPEC 8.6).
inline constexpr double kInteractionSettleSeconds = 0.150;
/// A load that takes longer than this shows its progress (SPEC 8.4).
inline constexpr double kLoadProgressDelaySeconds = 0.300;
/// How often the progress shown is refreshed meanwhile.
inline constexpr double kLoadProgressRefreshSeconds = 0.100;
/// The watched folder must be quiet this long before it is refreshed (M7).
inline constexpr double kFolderRefreshSettleSeconds = 0.300;
/// Continuous folder changes cannot postpone an auto-refresh past this ceiling.
inline constexpr double kFolderRefreshMaxWaitSeconds = 2.000;
/// The smallest memory budget the Settings window can set.
inline constexpr uint64_t kMinMemoryBudget = 256ull << 20;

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

/// Where a load job stands (SPEC 8.4: discovered -> metadataReady ->
/// decoding -> publishing -> ready, or failed / cancelled / stale).
enum class LoadState : uint8_t { Discovered, MetadataReady, Decoding, Publishing, Ready, Failed, Cancelled, Stale };

/// Output buffers of a decode, one allocation per attribute.
struct CloudBuffers {
  AllocationId positions = 0;
  AllocationId intensity = 0;  // 0 when absent
  AllocationId rgba = 0;
  AllocationId label = 0;
  PackedPosition* positionsPtr = nullptr;
  IntensityValue* intensityPtr = nullptr;
  Rgba8* rgbaPtr = nullptr;
  LabelValue* labelPtr = nullptr;

  std::vector<AllocationId> ids() const {
    std::vector<AllocationId> out;
    for (AllocationId id : {positions, intensity, rgba, label}) {
      if (id != 0) out.push_back(id);
    }
    return out;
  }
};

/// One file being loaded: for the user's request, by prefetch (single mode)
/// or for a visible cloud that is not the active one (overlay mode, SPEC 8.8).
struct LoadJob {
  enum class Role : uint8_t { Request, Prefetch, Visible };
  enum class Phase : uint8_t {
    Header,            // the header is read again first (reload, earlier failure, not scanned yet)
    WaitingForMemory,  // admitted, waits until memory being freed is gone
    Decoding,          // on a decode thread
    Shrinking,         // copying into right-sized buffers (many invalid points, ADR-021)
    Publishing,        // handed to the GPU backend (uploading)
  };

  uint64_t id = 0;
  FileId file = 0;  // 0 for the synthetic debug cloud
  uint64_t epoch = 0;
  Role role = Role::Request;
  Phase phase = Phase::Header;
  int rank = -1;  // prefetch priority (0 = best)
  SwitchCamera camera = SwitchCamera::Policy;  // once shown
  bool cancelled = false;  // superseded or Esc; the result is dropped
  bool retriedStale = false;
  std::shared_ptr<std::atomic<bool>> cancel;
  std::shared_ptr<std::atomic<uint64_t>> progress;  // source records decoded
  std::shared_ptr<const io::CloudHeader> header;
  io::DecodePlan plan;
  uint64_t peakBytes = 0;  // reserved before decoding (SPEC 8.4)
  CloudBuffers buffers;
  CloudBuffers shrunk;  // Shrinking: the right-sized copies
  std::optional<DisplayCloud> cloud;  // decoded: shrinking or publishing
  std::unordered_set<AllocationId> unpublished;
  double decodedAt = 0.0;

  bool running() const noexcept { return phase == Phase::Decoding || phase == Phase::Shrinking; }
};

// ---- Events produced off the main thread ----------------------------------

struct GenerationFinished {
  uint64_t jobId = 0;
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
  uint32_t groupId = 1;
  bool done = false;
  bool complete = true;
  std::vector<workspace::ListedFile> files;
};

/// Headers read for the file list.
struct HeadersRead {
  uint64_t epoch = 0;
  uint64_t scanId = 0;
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
  uint64_t checkId = 0;
  FileId file = 0;
  bool fromReload = false;
  std::string canonicalPath;
  io::FileRevision revision;
  io::ReadError error;
};

/// The decoded points were copied into right-sized buffers.
struct ShrinkFinished {
  uint64_t jobId = 0;
};

/// A pick window read back by the GPU backend.
struct PickReadbackEvent {
  PickReadback readback;
};

/// Single source record read back for the Point Inspector.
struct PointRecordReadEvent {
  uint64_t epoch = 0;
  uint64_t inspectId = 0;
  SourcePointRecord record;
  io::ReadError error;
};

/// A frame reached the screen (time read from the engine's clock when the
/// backend reported it).
struct FramePresentedEvent {
  uint64_t frameId = 0;
  double at = 0.0;
  bool onScreen = true;
};

using CoreEvent = std::variant<GenerationFinished, AllocationPublishedEvent, AllocationReleasedEvent, ScanListed,
                               HeadersRead, LoadHeaderRead, LoadFinished, ShrinkFinished, StatChecked,
                               PickReadbackEvent, PointRecordReadEvent, FramePresentedEvent>;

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
  /// deliverFramePresented() (any thread): reads the clock and enqueues only.
  void framePresented(uint64_t frameId, bool onScreen) noexcept;

  // Facade operations (main thread). These may throw; Engine wraps them.
  OpenResult openFolder(const char* utf8Path);
  OpenResult openFile(const char* utf8Path);
  OpenResult addFile(const char* utf8Path, bool overlayInViewport);
  OpenResult addFolder(const char* utf8Path, bool overlayInViewport);
  void removeFile(FileId id, bool userExcluded = true, FileId duplicateOwner = 0);
  void clearWorkspace();
  void setQuery(const char* utf8);
  void selectFile(FileId id, bool fitActive);
  void setVisible(FileId id, bool visible);
  std::vector<FileRow> fileRows() const;
  void perform(Action action);
  void setPointSize(float pointSizePt);
  void setSwitchPolicy(SwitchPolicy policy);
  void setLabelPalette(LabelPalette palette);
  void setCanvasTheme(CanvasTheme theme);
  void setEyeDomeLighting(bool enabled);
  void setSettings(const ViewerSettings& settings);
  ViewerSettings settings() const;
  ViewerSettings defaultSettings() const;
  void notifyFolderChanged();
  void debugLoadSyntheticCloud(uint32_t pointCount);
  void debugSetCacheEnabled(bool enabled);
  void setViewport(uint32_t widthPx, uint32_t heightPx, float backingScale);
  bool handleKey(const KeyEvent& event, Focus focus);
  void handlePointer(const PointerEvent& event);
  void releaseAllInputs() noexcept;
  bool wantsContinuousRedraw() const noexcept;
  double nextDeadline() const noexcept;
  void onMemoryPressure(int32_t level);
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
  DisplayMode mode() const noexcept { return mode_; }
  const std::unordered_set<FileId>& visibleFiles() const noexcept { return visible_; }
  const std::unordered_set<FileId>& overlayVisibleFiles() const noexcept { return overlayVisible_; }
  /// Overlay mode: the ready visible clouds other than the active one.
  const std::unordered_map<FileId, DisplayCloud>& overlayClouds() const noexcept { return overlayClouds_; }
  const workspace::Workspace& workspace() const noexcept { return workspace_; }
  FileId selectedFile() const noexcept { return selected_; }
  FileId requestedFile() const noexcept { return requested_; }
  /// A load that is not cancelled is in flight (request or prefetch).
  bool loadInFlight() const noexcept;
  size_t liveAllocationCount() const noexcept { return ledger_.liveCount(); }
  const loading::MemoryLedger& ledger() const noexcept { return ledger_; }
  const loading::CloudCache& cache() const noexcept { return cache_; }
  const std::vector<std::unique_ptr<LoadJob>>& jobs() const noexcept { return jobs_; }
  LoadState loadStateOf(FileId file) const;
  void setMemoryBudget(uint64_t bytes);
  void setPointBudget(uint64_t points) noexcept { pointBudget_ = points; }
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
    FileId file = 0;
    std::string sourceName;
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
    double worldZYaw = 0.0;
    double zoom = 1.0;
    struct TrackballStep {
      double prevX = 0.0, prevY = 0.0, currX = 0.0, currY = 0.0;
    };
    std::vector<TrackballStep> trackballSteps;
  };
  /// A mouse button that is down: a click until it moves more than 3 px.
  struct Press {
    bool active = false;
    bool left = true;
    DragMode mode = DragMode::None;
    double pendingDx = 0.0;  // movement before the drag threshold
    double pendingDy = 0.0;
    double startX = 0.0;
    double startY = 0.0;
    double lastX = 0.0;
    double lastY = 0.0;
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
  /// Allocates output buffers for `capacity` points (main thread). Throws
  /// std::bad_alloc after releasing what it allocated.
  CloudBuffers allocateBuffers(uint64_t capacity, bool intensity, bool rgba, bool label);
  void releaseBuffers(CloudBuffers& buffers) noexcept;

  // Workspace (EngineWorkspace.cpp)
  /// Replaces the workspace (SPEC 8.3). `keepDisplayed` keeps the cloud on
  /// screen (dimmed) until its replacement is ready (debug synthetic clouds).
  void beginWorkspace(WorkspaceKind kind, const std::filesystem::path& root, bool keepDisplayed = false);
  void startWalk(bool refresh, uint32_t groupId = 1, bool overlayOnScan = false);
  void scheduleHeaderReads(const std::vector<FileId>& ids);
  void schedulePendingHeaders();
  void applyRefresh(const std::vector<workspace::ListedFile>& listing, uint32_t groupId = 1);
  FileId refreshFile(workspace::FileEntry& entry, io::FileRevision revision, const std::string& target);
  void invalidateFile(FileId id);
  void reloadChangedFiles(const std::vector<FileId>& changed);
  bool boundsVisibleInFrustum(const Bounds3d& bounds) const noexcept;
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

  // Loading, cache and memory (EngineLoading.cpp)
  /// Loads `file` for the user's request: shows it from the cache, takes over
  /// a prefetch of it, or starts a job.
  void requestLoad(FileId file, SwitchCamera camera, bool reload);
  /// Starts a job. A request reads the header first when needed; a prefetch
  /// uses the scanned header and is admitted at once (or not at all).
  LoadJob* startJob(FileId file, LoadJob::Role role, int rank, SwitchCamera camera, bool reload);
  void startHeaderPhase(LoadJob& job);
  /// SPEC 8.4: plan a decode against resident memory, evicting cached clouds
  /// or choosing a subset as allowed. False if the job was dropped.
  bool admit(LoadJob& job);
  /// Reserve the planned peak and start decoding only when it actually fits.
  void tryStartWaiting();
  void startDecode(LoadJob& job);
  void beginPublish(LoadJob& job);
  void completePublish(uint64_t jobId);
  LoadJob* findJob(uint64_t id) noexcept;
  LoadJob* liveJobFor(FileId file) noexcept;  // not cancelled, this workspace
  LoadJob* requestJob() noexcept;
  LoadJob* prefetchJob() noexcept;
  void cancelJob(LoadJob& job) noexcept;
  /// Removes cancelled jobs that no worker holds any more, releasing their memory.
  void sweepJobs() noexcept;
  /// Removes a job and releases everything it holds.
  void retireJob(uint64_t id) noexcept;
  void jobEnded();
  uint64_t jobBytes(const LoadJob& job) const noexcept;
  /// Released allocations, cancelled jobs and temporary point inspection buffers.
  uint64_t transientBytes() const noexcept;
  uint64_t cloudBytes(const DisplayCloud& cloud) const noexcept;
  /// The selection moved to `target`: requests for other files become
  /// prefetches when they are in the new prefetch window, else are cancelled;
  /// prefetches outside it are cancelled (SPEC 8.3 / 8.4).
  void retargetJobs(FileId target);
  std::vector<FileId> prefetchWindow(FileId around) const;
  void schedulePrefetch();
  bool cacheable(const DisplayCloud& cloud) const noexcept;
  void cacheCloud(DisplayCloud cloud, bool shown);
  void evictCached(FileId file) noexcept;
  /// Drops cached clouds: every one, or only the prefetched ones never shown.
  void dropCache(bool prefetchedOnly) noexcept;
  std::vector<loading::EvictionCandidate> evictionCandidates(FileId around) const;
  /// Puts `cloud` on screen; the cloud there until now goes to the cache.
  void showCloud(DisplayCloud cloud, SwitchCamera camera, bool fromCache);
  void stashDisplayed(FileId incoming);
  bool showFromCache(FileId file, SwitchCamera camera);
  void cancelRequests() noexcept;
  bool cancelLoad();
  void dropLoadRequests() noexcept;
  void failRequest(FileId file, FileError error, uint64_t requiredBytes = 0);
  void stopProgress() noexcept;
  void startStatCheck(FileId file, bool fromReload);
  void handleEvent(LoadHeaderRead& event);
  void handleEvent(LoadFinished& event);
  void handleEvent(ShrinkFinished& event);

  // Overlay mode (EngineOverlay.cpp, SPEC 8.8)
  bool overlay() const noexcept { return mode_ == DisplayMode::Overlay; }
  bool isVisible(FileId file) const noexcept { return overlay() && visible_.count(file) != 0; }
  /// The order the list shows: in overlay mode the pinned rows (visible, not
  /// matching the search) first, then the navigation list.
  std::vector<FileId> rowOrder() const;
  /// Sort key of a file in rowOrder(), without building it.
  int64_t rowRank(FileId file) const noexcept;
  bool pinned(FileId file) const noexcept;
  /// The visible files in row order.
  std::vector<FileId> visibleInRowOrder() const;
  void toggleOverlayMode();
  void enterOverlayMode();
  void leaveOverlayMode();
  /// ↑ / ↓ in overlay mode: the next visible cloud in row order (stops at the ends).
  void overlayStep(int direction, SwitchCamera camera);
  /// Turns a toggle off; the active cloud passes to the nearest visible one.
  void hideCloud(FileId file);
  /// The visible file nearest to `from` in rows of `order` (the row order
  /// taken before `from` left), a tie going down; 0 when none is left.
  FileId nearestVisible(const std::vector<FileId>& order, FileId from) const noexcept;
  /// A cloud that cannot be loaded in full next to the other visible clouds.
  void refuseVisible(FileId file);
  /// Whether `file` loads in full next to the other visible clouds (SPEC 8.8);
  /// true when its header is not known yet (decided when its load starts).
  bool fitsAlongsideVisible(FileId file) const;
  /// Estimated memory of the visible clouds that are not loaded yet, apart from `except`.
  uint64_t queuedVisibleBytes(FileId except) const;
  /// Whether the clouds visible next to `file` leave no room for a subset.
  bool othersVisible(FileId file) const noexcept;
  bool readyOnScreen(FileId file) const noexcept;
  /// The active cloud leaves the screen: it stays drawn when still visible.
  void parkDisplayed();
  /// Moves a cached cloud of a visible file onto the screen.
  bool adoptVisibleFromCache(FileId file);
  void releaseOverlayCloud(FileId file, bool keepInCache) noexcept;
  void releaseOverlayClouds(bool keepInCache) noexcept;
  LoadJob* visibleJob() noexcept;
  /// Loads the next visible cloud that is not ready, one at a time in row order.
  void scheduleVisibleLoads();
  bool fitVisible();
  /// The drawn cloud whose robust centre is in view and nearest to the view
  /// line (SPEC 8.7 fallbacks); null when none is in view.
  const DisplayCloud* nearestDrawnToViewLine() const noexcept;
  /// By Cloud legend lines (overlay mode, SPEC 8.8).
  void fillCloudLegend(LegendInfo& legend) const;

  // Synthetic debug cloud, backend events and timers (EngineImpl.cpp)
  void handleEvent(GenerationFinished& event);
  void handleEvent(const AllocationPublishedEvent& event);
  void handleEvent(const AllocationReleasedEvent& event);
  void handleEvent(const FramePresentedEvent& event);
  void onTimer(TimerKind kind);
  bool canPerform(Action action) const noexcept;

  // View: camera commands, colour modes, snapshots (EngineView.cpp)
  /// Frames the active cloud (F / ⌥F). False when there is nothing to frame.
  bool fitActive(bool fullExtent);
  /// The palette a cloud's labels use: the chosen one, or by format when Automatic.
  LabelPalette labelPaletteFor(const DisplayCloud& cloud) const noexcept;
  bool frameBounds(const Bounds3d& bounds, PivotSource source);
  void resetView();
  bool canResetPivot() const noexcept;
  void resetPivot();
  double activeRadius() const noexcept;
  double panFallbackDepth() const noexcept;
  /// The clouds the next frame draws (single mode: the one on screen).
  std::vector<const DisplayCloud*> drawnClouds() const;
  bool hasDrawnPoints() const noexcept;
  ColorMode colorModeFor(const DisplayCloud& cloud) const noexcept;
  void choosePreferredColorMode(ColorMode mode);
  /// Camera when a switched-to cloud appears: Reset View for the first cloud,
  /// otherwise the switch's intent and policy (SPEC 8.7).
  void applySwitchCamera(SwitchCamera camera, const Bounds3d& previousBounds);
  void setPivot(Vec3d pivot, PivotSource source);
  void startCenterAnimation();
  /// Finishes animations at once, before the camera is changed otherwise.
  void settleCamera();
  /// Advances clock-driven motion (centring, held ← / →) to `t`.
  void advanceAnimations(double t);
  void showPivotMarker();
  float pivotMarkerAlpha(double t) const noexcept;
  void fillInspector(InspectorInfo& inspector) const;
  /// The state a row shows (spinner, warning, ready) and its error.
  RowState rowState(const workspace::FileEntry& entry, FileError& error) const;
  /// Revision of the rows' content: the workspace's entries and the rows'
  /// states, not the selection (SPEC 7.2).
  uint64_t rowsRevision() const noexcept;

  // Input (EngineInput.cpp)
  bool handleArrowKey(const KeyEvent& event, Focus focus);
  void stopArrowHold() noexcept;
  /// A rotation or zoom gesture begins: auto-pick first when the pivot is off screen.
  void beginRotateOrZoom();
  void applyRotation(double dYaw, double dPitch);
  void applyWorldZRotation(double dYaw);
  void applyTrackballRotation(double prevX, double prevY, double currX, double currY);
  void applyZoom(double scale);
  void applyPan(double dxPx, double dyPx);
  void applyDrag(double prevX, double prevY, double currX, double currY, double dxPx, double dyPx);

  // Picking (EnginePicking.cpp)
  void requestPick(PickPurpose purpose, int32_t xPx, int32_t yPx, bool center);
  /// Puts the pending pick into the frame being built.
  void submitPick(RenderSceneSnapshot& snap);
  void handleEvent(PickReadbackEvent& event);
  void handleEvent(PointRecordReadEvent& event);
  /// Drops the pending pick; an auto-pick falls back to a point on the view line.
  void abandonPick() noexcept;
  void discardPendingPick() noexcept;
  void finishPick(const PendingPick& pick, const Vec3d* point, const DisplayCloud* hitCloud, uint64_t displayIndex);
  void startPointRecordRead(const DisplayCloud& cloud, uint64_t displayIndex, const Vec3d& displayWorld);
  void submitPointRecordRead(Dataset dataset, int lasRgbShift);
  void cancelCompressedRead() noexcept;
  void invalidatePickedPoint(FileId file) noexcept;
  void resolveAutoPick(const Vec3d* point);
  /// SPEC 8.7 levels 3-4: a point on the view line at the distance of the
  /// visible cloud's robust centre (when it is in view), else of the old pivot.
  Vec3d autoPickFallback() const noexcept;

  // Configuration and services
  std::unique_ptr<SteadyClock> ownedClock_;
  const Clock* clock_ = nullptr;
  std::unique_ptr<HeapAllocator> ownedAllocator_;
  GpuAllocator* allocator_ = nullptr;
  loading::MemoryLedger ledger_;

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
  std::string singleFileName_;  // retained even while the file is missing
  uint64_t nextStatCheck_ = 0;
  std::unordered_map<FileId, uint64_t> pendingStats_;
  uint64_t scanId_ = 0;
  uint64_t headerBatchId_ = 0;
  std::shared_ptr<std::atomic<bool>> scanCancel_;
  bool walking_ = false;
  bool refreshing_ = false;  // the current walk can be superseded by a newer refresh
  bool overlayOnScan_ = false;  // the current walk is a viewport drop
  struct PendingWalk {
    uint32_t groupId = 1;
    bool refresh = false;
    bool overlayOnScan = false;
  };
  std::vector<PendingWalk> pendingWalkGroups_;
  std::unordered_set<FileId> pendingOutsideViewCheck_;
  bool autoSelectAfterWalk_ = false;
  std::optional<double> folderDirtySince_;
  bool folderDirtyDuringWalk_ = false;
  std::vector<workspace::ListedFile> refreshListing_;
  uint32_t pendingHeaderReads_ = 0;
  std::optional<Carry> carry_;

  // Selection, loading and the cache (SPEC 8.3 / 8.4)
  FileId selected_ = 0;
  FileId requested_ = 0;
  std::vector<std::unique_ptr<LoadJob>> jobs_;
  loading::CloudCache cache_;
  bool cacheEnabled_ = true;
  int lastDirection_ = 1;                    // the last move in the list: +1 down, -1 up
  std::unordered_set<FileId> prefetchSkipped_;  // did not fit; tried again after the next switch
  std::unordered_map<FileId, LoadState> outcomes_;  // a job that ended cancelled or stale
  FileId debounceFile_ = 0;
  SwitchCamera debounceCamera_ = SwitchCamera::Policy;
  double lastSwitchAt_ = -1.0e9;
  double switchedAt_ = 0.0;  // for PerfInfo::lastLoadMs and the switch-to-frame time
  uint64_t nextJobId_ = 1;
  // Empty until the first view in this workspace. A failed reload retires the
  // GPU buffers, but the camera and its picked pivot still belong to this file.
  std::optional<FileId> cameraFile_;
  bool cancelledStatus_ = false;
  FileId failedFile_ = 0;
  FileError failure_ = FileError::None;
  uint64_t failureBytes_ = 0;  // ExceedsMemoryBudget: what the file needs
  bool showProgress_ = false;  // the request has taken more than 300 ms
  std::optional<DisplayCloud> displayed_;  // the active cloud on screen (single mode: also the dimmed old one)
  // Overlay mode (SPEC 8.8)
  DisplayMode mode_ = DisplayMode::Single;
  std::unordered_set<FileId> visible_;         // overlay mode's toggles; empty in single mode
  std::unordered_set<FileId> overlayVisible_;  // saved when leaving overlay mode
  std::unordered_map<FileId, DisplayCloud> overlayClouds_;  // ready visible clouds but the active one
  std::unordered_set<FileId> retryVisible_;    // failed files turned on again: read once more
  std::shared_ptr<std::atomic<bool>> syntheticCancel_;
  bool syntheticLoading_ = false;
  double lastLoadMs_ = 0.0;
  io::DecodeTimings lastTimings_;
  double lastPublishMs_ = 0.0;
  // Switch -> first frame on screen (SPEC 11 performance targets).
  bool awaitingFirstFrame_ = false;
  bool firstFrameFromCache_ = false;
  uint64_t firstFrameId_ = 0;
  double lastSwitchToFrameMs_ = -1.0;
  bool lastSwitchFromCache_ = false;
  bool lastSwitchOnScreen_ = true;
  uint64_t switchSamples_ = 0;
  double lastPickMs_ = -1.0;

  // Camera and input
  CameraState camera_;
  // Last framed scene, independent of the active cloud's rotation pivot.
  Bounds3d fittedBounds_;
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
  SwitchPolicy switchPolicy_ = SwitchPolicy::AlwaysFrame;
  double smartThreshold_ = camera::kDefaultSmartThreshold;
  double arrowStepRadians_ = degToRad(5.0);  // SPEC 8.5: a press turns 5 degrees (Settings)
  bool pivotMarkerAlways_ = false;
  bool autoPickOffscreen_ = true;
  RotationMode rotationMode_ = RotationMode::Trackball;
  double rotationSensitivity_ = 1.0;
  uint64_t physicalMemoryBytes_ = 0;

  // Picking
  bool pickingPivot_ = false;
  double pickRequestedAt_ = 0.0;
  std::optional<PendingPick> pick_;
  uint64_t nextPickId_ = 1;
  std::optional<DeferredMotion> deferred_;
  PickedPointInfo pickedPoint_;
  uint64_t activePickInspectId_ = 0;
  uint64_t pivotInspectId_ = 0;  // only this record may refine the current pivot
  // One LZF read can hold the entire compressed file and its decoded planes.
  // Keep its reservation until completion and coalesce later picks to the newest.
  uint64_t compressedReadId_ = 0;
  std::shared_ptr<std::atomic<bool>> compressedReadCancel_;
  std::optional<Dataset> queuedCompressedRead_;

  // Presentation state
  /// The mode the user chose; each cloud falls back when it lacks the
  /// attribute (SPEC 8.6). RGB first, so a file with colours shows them.
  ColorMode preferredColorMode_ = ColorMode::Rgb;
  LabelPalette labelPalette_ = LabelPalette::Automatic;
  CanvasTheme canvasTheme_ = CanvasTheme::Dark;
  bool eyeDomeLighting_ = false;
  float pointSizePt_ = 2.0f;
  bool hudVisible_ = true;
  bool inspectorVisible_ = false;
  bool perfVisible_ = false;
  uint64_t pointBudget_ = 0;  // set from render::kDefaultPointBudget
  uint64_t frameId_ = 0;
  uint64_t lastFramePoints_ = 0;

  // UI snapshot bookkeeping
  uint64_t uiRevision_ = 1;
  mutable uint64_t rowsRevision_ = 1;
  mutable uint64_t rowsKey_ = 0;
  Toast toast_;
  uint64_t toastSerial_ = 0;
  ErrorCode lastError_ = ErrorCode::None;
  uint64_t errorSerial_ = 0;
  bool redrawRequested_ = false;
  bool shutDown_ = false;
};

/// Maps a reader error to the code the App shows.
FileError toFileError(const io::ReadError& error) noexcept;
/// The file's format: from the header (compressed LAS is Laz), else the extension.
FileFormat fileFormatOf(const workspace::FileEntry& entry) noexcept;
/// The offending value of the entry's read failure, when the App shows it
/// ("LAS 1.1 isn't supported"); empty otherwise.
std::string failureDetail(const workspace::FileEntry& entry);
/// LAZ (SPEC 8.1): marks the entry as failed with LazUnsupported, like a read
/// failure that is retried only once the file changed. True if it was LAZ.
bool markIfUnsupported(workspace::FileEntry& entry);
AxisUnitInfo toAxisUnitInfo(const io::AxisUnit& unit);

}  // namespace pointloom
