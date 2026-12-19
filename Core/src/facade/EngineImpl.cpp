#include "facade/EngineImpl.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <new>

#include "render/PointBudget.hpp"

namespace pointloom {
namespace {

constexpr size_t kMaxEventsPerCall = 64;
constexpr uint32_t kMaxSyntheticPoints = 50'000'000;
constexpr uint64_t kDefaultBudgetCap = 2ull << 30;  // 2 GiB

uint64_t defaultMemoryBudget(uint64_t physicalBytes) {
  if (physicalBytes == 0) return kDefaultBudgetCap;
  return std::min<uint64_t>(kDefaultBudgetCap, physicalBytes / 100 * 12);
}

}  // namespace

Engine::Impl::Impl(const EngineConfig& config) {
  if (config.clock != nullptr) {
    clock_ = config.clock;
  } else {
    ownedClock_ = std::make_unique<SteadyClock>();
    clock_ = ownedClock_.get();
  }
  if (config.allocator != nullptr) {
    allocator_ = config.allocator;
  } else {
    ownedAllocator_ = std::make_unique<HeapAllocator>();
    allocator_ = ownedAllocator_.get();
  }
  physicalMemoryBytes_ = config.physicalMemoryBytes;
  ledger_.setBudget(defaultMemoryBudget(config.physicalMemoryBytes));
  pointBudget_ = render::kDefaultPointBudget;
  if (config.decodeExecutor != nullptr) {
    decode_ = config.decodeExecutor;
  } else {
    ownedDecode_ = std::make_unique<TaskRunner>(config.workerThreads);
    decode_ = ownedDecode_.get();
  }
  if (config.ioExecutor != nullptr) {
    io_ = config.ioExecutor;
  } else {
    ownedIo_ = std::make_unique<TaskRunner>(config.ioThreads);
    io_ = ownedIo_.get();
  }
  allocator_->setEventSink(this);
  camera_.pivotSource = PivotSource::None;
}

Engine::Impl::~Impl() { shutdown(); }

// ---- BackendEventSink -------------------------------------------------------

void Engine::Impl::allocationPublished(AllocationId id) noexcept {
  try {
    events_.push(AllocationPublishedEvent{id});
    notifier_.signalPendingWork();
  } catch (...) {
    // Out of memory while enqueuing; nothing sensible to do on this thread.
  }
}

void Engine::Impl::allocationReleased(AllocationId id, size_t bytes) noexcept {
  try {
    events_.push(AllocationReleasedEvent{id, bytes});
    notifier_.signalPendingWork();
  } catch (...) {
  }
}

void Engine::Impl::framePresented(uint64_t frameId, bool onScreen) noexcept {
  try {
    events_.push(FramePresentedEvent{frameId, clock_->nowSeconds(), onScreen});
    notifier_.signalPendingWork();
  } catch (...) {
    // Out of memory while enqueuing: this measurement is lost.
  }
}

// ---- Commands ---------------------------------------------------------------

void Engine::Impl::perform(Action action) {
  switch (action) {
    case Action::Next:
      step(+1, SwitchCamera::Policy);
      break;
    case Action::NextKeepView:
      step(+1, SwitchCamera::KeepView);  // ⌘↓ always keeps the view (ADR-008)
      break;
    case Action::Previous:
      step(-1, SwitchCamera::Policy);
      break;
    case Action::PreviousKeepView:
      step(-1, SwitchCamera::KeepView);
      break;
    case Action::BrowseEnclosingFolder:
      browseEnclosingFolder();
      break;
    case Action::ReloadFolder:
      reloadFolder();
      break;
    case Action::FitActive:
      fitActive(false);
      break;
    case Action::FitActiveFullExtent:
      fitActive(true);
      break;
    case Action::ResetView:
      resetView();
      break;
    case Action::FitVisible:
      fitVisible();
      break;
    case Action::ToggleOverlayMode:
      toggleOverlayMode();
      break;
    case Action::PointSizeUp:
      setPointSize(pointSizePt_ + 1.0f);
      break;
    case Action::PointSizeDown:
      setPointSize(pointSizePt_ - 1.0f);
      break;
    case Action::ToggleHud:
      hudVisible_ = !hudVisible_;
      markUiChanged();
      break;
    case Action::ToggleInspector:
      inspectorVisible_ = !inspectorVisible_;
      markUiChanged();
      break;
    case Action::TogglePerf:
      perfVisible_ = !perfVisible_;
      markUiChanged();
      break;
    case Action::CancelLoad:
      cancelLoad();
      break;
    case Action::ColorHeight:
      choosePreferredColorMode(ColorMode::Height);
      break;
    case Action::ColorIntensity:
      choosePreferredColorMode(ColorMode::Intensity);
      break;
    case Action::ColorRgb:
      choosePreferredColorMode(ColorMode::Rgb);
      break;
    case Action::ColorLabel:
      choosePreferredColorMode(ColorMode::Label);
      break;
    case Action::ColorByCloud:
      choosePreferredColorMode(ColorMode::ByCloud);
      break;
    case Action::PickPivot:
      // P enters the pick mode; P again or Esc leaves it (SPEC 8.7).
      if (pickingPivot_) {
        pickingPivot_ = false;
        if (pick_ && pick_->purpose == PickPurpose::Click) abandonPick();
      } else if (hasDrawnPoints()) {
        pickingPivot_ = true;
      }
      markUiChanged();
      break;
    case Action::PivotAtScreenCenter:
      if (hasDrawnPoints() && viewport_.valid()) {
        requestPick(PickPurpose::ScreenCenter, static_cast<int32_t>(viewport_.widthPx / 2.0),
                    static_cast<int32_t>(viewport_.heightPx / 2.0), false);
      }
      break;
    case Action::ResetPivot:
      resetPivot();
      break;
    default:
      // Implemented in later milestones (see SPEC section 11).
      break;
  }
}

bool Engine::Impl::canPerform(Action action) const noexcept {
  switch (action) {
    case Action::Next:
    case Action::Previous:
    case Action::NextKeepView:
    case Action::PreviousKeepView:
      return overlay() ? !visible_.empty() : !workspace_.navigation().empty();
    case Action::BrowseEnclosingFolder:
      return workspace_.kind() == WorkspaceKind::SingleFile;
    case Action::ReloadFolder:
      return workspace_.kind() != WorkspaceKind::None;
    case Action::FitActive:
    case Action::FitActiveFullExtent:
    case Action::ResetView:
    case Action::ToggleHud:
    case Action::ToggleInspector:
    case Action::TogglePerf:
    case Action::PointSizeUp:
    case Action::PointSizeDown:
    case Action::ColorHeight:
    case Action::ColorIntensity:
    case Action::ColorRgb:
    case Action::ColorLabel:
    case Action::ColorByCloud:
    case Action::ToggleOverlayMode:
      return true;
    case Action::FitVisible:
      return hasDrawnPoints();
    case Action::PickPivot:
      return pickingPivot_ || hasDrawnPoints();
    case Action::PivotAtScreenCenter:
      return hasDrawnPoints();
    case Action::ResetPivot:
      return canResetPivot();
    case Action::CancelLoad:
      return requested_ != 0 || const_cast<Impl*>(this)->requestJob() != nullptr || debounceFile_ != 0;
    default:
      return false;  // later milestones: the key passes through
  }
}

void Engine::Impl::debugLoadSyntheticCloud(uint32_t pointCount) {
  if (shutDown_) return;
  const uint64_t count = std::clamp<uint32_t>(pointCount, 1u, kMaxSyntheticPoints);

  // A new (empty) workspace: stale results from the previous one are dropped.
  beginWorkspace(WorkspaceKind::None, {}, /*keepDisplayed=*/true);
  auto owned = std::make_unique<LoadJob>();
  LoadJob& job = *owned;
  job.id = nextJobId_++;
  job.file = 0;
  job.epoch = workspaceEpoch_;
  job.role = LoadJob::Role::Request;
  job.phase = LoadJob::Phase::Decoding;
  job.cancel = std::make_shared<std::atomic<bool>>(false);
  job.progress = std::make_shared<std::atomic<uint64_t>>(0);
  // Positions and every attribute, so all colour modes can be tried.
  job.buffers = allocateBuffers(count, true, true, true);
  const CloudBuffers buffers = job.buffers;
  const uint64_t id = job.id;
  const std::shared_ptr<std::atomic<bool>> cancel = job.cancel;
  jobs_.push_back(std::move(owned));
  syntheticCancel_ = cancel;
  syntheticLoading_ = true;
  markUiChanged();
  requestRedraw();

  SyntheticTarget target;
  target.positions = buffers.positionsPtr;
  target.intensity = buffers.intensityPtr;
  target.rgba = buffers.rgbaPtr;
  target.label = buffers.labelPtr;
  SyntheticCloudSpec spec;
  spec.pointCount = count;

  const bool submitted = decode_->submit([this, id, count, spec, target, cancel] {
    GenerationFinished ev;
    ev.jobId = id;
    ev.pointCount = count;
    const auto t0 = std::chrono::steady_clock::now();
    ev.stats = generateSyntheticCloud(spec, target, cancel.get());
    ev.cancelled = !ev.stats.has_value();
    ev.elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // Worker threads never touch engine state; they only enqueue (ADR-013).
    events_.push(std::move(ev));
    notifier_.signalPendingWork();
  });
  if (!submitted) {
    retireJob(id);
    syntheticLoading_ = false;
  }
}

// ---- Viewport and input ----------------------------------------------------------

void Engine::Impl::setViewport(uint32_t widthPx, uint32_t heightPx, float backingScale) {
  const double scale = backingScale > 0.0f ? static_cast<double>(backingScale) : 1.0;
  if (viewport_.widthPx == widthPx && viewport_.heightPx == heightPx && viewport_.backingScale == scale) {
    return;
  }
  viewport_.widthPx = widthPx;
  viewport_.heightPx = heightPx;
  viewport_.backingScale = scale;
  // Reuse the original fit, including full extent or an explicit Fit Visible.
  // Overlay restores hidden clouds with Keep View, so the fitted camera
  // must track the viewport even while all clouds are hidden.
  if (viewport_.valid() && !fittedBounds_.empty()) {
    CameraState fitted = camera_;
    camera::fitBounds(fitted, viewport_, fittedBounds_, camera_.pivotSource);
    if (length(fitted.eyeWorld - camera_.eyeWorld) > 0.0) {
      camera_.eyeWorld = fitted.eyeWorld;
      interacting_ = true;
      timers_.schedule(TimerKind::InteractionSettle, now() + kInteractionSettleSeconds);
    }
  }
  requestRedraw();
}

double Engine::Impl::nextDeadline() const noexcept {
  const double earliest = timers_.earliest();
  if (!std::isfinite(earliest)) return -1.0;
  return std::max(0.0, earliest - now());
}

void Engine::Impl::setEventCallback(EventCallback callback, void* context) noexcept {
  notifier_.set(callback, context);
  // Deliver work that was queued before the callback existed.
  if (callback != nullptr && !events_.empty()) notifier_.signalPendingWork();
}

// ---- Event processing ---------------------------------------------------------------

void Engine::Impl::processPendingEvents() {
  notifier_.beginProcessing();
  for (TimerKind kind : timers_.takeDue(now())) onTimer(kind);

  size_t processed = 0;
  while (processed < kMaxEventsPerCall) {
    std::vector<CoreEvent> batch = events_.popBatch(kMaxEventsPerCall - processed);
    if (batch.empty()) break;
    processed += batch.size();
    for (CoreEvent& event : batch) {
      std::visit([this](auto& e) { handleEvent(e); }, event);
    }
  }
  if (!events_.empty()) notifier_.signalPendingWork();
}

void Engine::Impl::onTimer(TimerKind kind) {
  switch (kind) {
    case TimerKind::InteractionSettle:
      interacting_ = false;
      requestRedraw();  // draw every point again
      break;
    case TimerKind::LoadDebounce: {
      // 80 ms without another switch: load the file that is still requested.
      const FileId file = debounceFile_;
      debounceFile_ = 0;
      if (file != 0 && file == requested_ && file == selected_) requestLoad(file, debounceCamera_, false);
      break;
    }
    case TimerKind::RotateHold:
      // ← / → held for 200 ms: rotate continuously, driven by the frames.
      if (hold_ && !hold_->continuous) {
        hold_->continuous = true;
        hold_->lastAdvanceAt = now();
        requestRedraw();
      }
      break;
    case TimerKind::PickTimeout:
      abandonPick();
      break;
    case TimerKind::LoadProgress:
      // The load has taken 300 ms: show its progress, refreshed while it lasts.
      if (requested_ != 0) {
        showProgress_ = true;
        markUiChanged();
        timers_.schedule(TimerKind::LoadProgress, now() + kLoadProgressRefreshSeconds);
      } else {
        stopProgress();
      }
      break;
    case TimerKind::PivotMarkerFade:
      if (now() >= markerHoldUntil_ + kPivotMarkerFadeSeconds - 1e-9) {
        markerFading_ = false;  // gone: one more frame without it
      } else {
        markerFading_ = true;  // fading: draw every frame until it is gone
        timers_.schedule(TimerKind::PivotMarkerFade, markerHoldUntil_ + kPivotMarkerFadeSeconds);
      }
      requestRedraw();
      break;
    case TimerKind::FolderRefresh:
      if (workspace_.kind() != WorkspaceKind::None) reloadFolder();
      break;
    case TimerKind::Count:
      break;
  }
}

// ---- Settings and the folder watcher (M7) ---------------------------------------------

ViewerSettings Engine::Impl::defaultSettings() const {
  ViewerSettings d;
  d.memoryBudgetBytes = defaultMemoryBudget(physicalMemoryBytes_);
  d.pointBudget = render::kDefaultPointBudget;
  d.rotationStepDegrees = 5.0;
  d.smartThreshold = camera::kDefaultSmartThreshold;
  return d;
}

ViewerSettings Engine::Impl::settings() const {
  ViewerSettings s;
  s.memoryBudgetBytes = ledger_.budget();
  s.pointBudget = pointBudget_;
  s.rotationStepDegrees = arrowStepRadians_ * 180.0 / kPi;
  s.smartThreshold = smartThreshold_;
  s.pivotMarkerAlways = pivotMarkerAlways_;
  s.autoPickOffscreen = autoPickOffscreen_;
  s.rotationMode = rotationMode_;
  s.rotationSensitivity = rotationSensitivity_;
  return s;
}

void Engine::Impl::setSettings(const ViewerSettings& in) {
  const ViewerSettings d = defaultSettings();
  auto finite = [](double v, double fallback) { return std::isfinite(v) ? v : fallback; };
  // At least 256 MiB, at most 75% of the memory of this Mac.
  const uint64_t maxBudget = std::max<uint64_t>(kMinMemoryBudget, physicalMemoryBytes_ / 4 * 3);
  const uint64_t budget = in.memoryBudgetBytes == 0 ? d.memoryBudgetBytes
                                                    : std::clamp(in.memoryBudgetBytes, kMinMemoryBudget, maxBudget);
  pointBudget_ = std::clamp<uint64_t>(in.pointBudget, 100'000, 50'000'000);
  arrowStepRadians_ = degToRad(std::clamp(finite(in.rotationStepDegrees, 5.0), 1.0, 45.0));
  smartThreshold_ = std::clamp(finite(in.smartThreshold, d.smartThreshold), 0.5, 20.0);
  pivotMarkerAlways_ = in.pivotMarkerAlways;
  autoPickOffscreen_ = in.autoPickOffscreen;
  rotationSensitivity_ = std::clamp(finite(in.rotationSensitivity, 1.0), 0.25, 3.0);
  if (in.rotationMode != rotationMode_) {
    rotationMode_ = in.rotationMode;
    if (rotationMode_ == RotationMode::Turntable) {
      camera::syncToTurntable(camera_);
      requestRedraw();
    }
  }
  const uint64_t previous = ledger_.budget();
  if (budget < previous) {
    // Less room: what was prefetched goes first, then whatever is not on screen (SPEC 8.4).
    if (LoadJob* job = prefetchJob()) cancelJob(*job);
    sweepJobs();
    dropCache(/*prefetchedOnly=*/true);
    if (ledger_.committedBytes() > budget) dropCache(false);
  }
  setMemoryBudget(budget);
  schedulePrefetch();
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::notifyFolderChanged() {
  if (workspace_.kind() == WorkspaceKind::None) return;
  if (walking_) {
    folderDirtyDuringWalk_ = true;
    return;
  }
  const double t = now();
  if (!folderDirtySince_) folderDirtySince_ = t;
  const double deadline = std::min(t + kFolderRefreshSettleSeconds,
                                   *folderDirtySince_ + kFolderRefreshMaxWaitSeconds);
  timers_.schedule(TimerKind::FolderRefresh, deadline);
}

void Engine::Impl::handleEvent(GenerationFinished& event) {
  LoadJob* job = findJob(event.jobId);
  if (job == nullptr || job->phase != LoadJob::Phase::Decoding) return;
  if (job->cancelled || job->epoch != workspaceEpoch_ || event.cancelled || !event.stats) {
    // Stale or cancelled: never shown, memory returned (SPEC 8.3 / 8.4).
    const bool current = !job->cancelled && job->epoch == workspaceEpoch_;
    retireJob(job->id);
    if (current) {
      syntheticLoading_ = false;
      markUiChanged();
      requestRedraw();
    }
    jobEnded();
    return;
  }
  DisplayCloud cloud;
  cloud.key = job->id;
  cloud.file = 0;
  cloud.epoch = job->epoch;
  cloud.positions = job->buffers.positions;
  cloud.intensity = job->buffers.intensity;
  cloud.rgba = job->buffers.rgba;
  cloud.label = job->buffers.label;
  cloud.positionData = job->buffers.positionsPtr;
  cloud.pointCount = event.pointCount;
  cloud.stats = *event.stats;
  cloud.timings.totalMs = event.elapsedMs;
  job->cloud = std::move(cloud);
  job->decodedAt = now();
  beginPublish(*job);
}

void Engine::Impl::handleEvent(const AllocationPublishedEvent& event) {
  for (auto& job : jobs_) {
    if (job->phase != LoadJob::Phase::Publishing || job->unpublished.erase(event.id) == 0) continue;
    if (job->unpublished.empty()) completePublish(job->id);
    return;
  }
}

void Engine::Impl::handleEvent(const AllocationReleasedEvent& event) {
  ledger_.freed(event.id);
  markUiChanged();
  tryStartWaiting();  // a decode may have waited for this memory
}

void Engine::Impl::handleEvent(const FramePresentedEvent& event) {
  if (!awaitingFirstFrame_ || firstFrameId_ == 0 || event.frameId < firstFrameId_) return;
  awaitingFirstFrame_ = false;
  lastSwitchToFrameMs_ = (event.at - switchedAt_) * 1000.0;
  lastSwitchFromCache_ = firstFrameFromCache_;
  lastSwitchOnScreen_ = event.onScreen;
  ++switchSamples_;
  markUiChanged();
}

void Engine::Impl::raiseToast(ToastKind kind) noexcept {
  toast_.kind = kind;
  toast_.serial = ++toastSerial_;
  markUiChanged();
}

// ---- Memory ---------------------------------------------------------------------------

Allocation Engine::Impl::allocateTracked(size_t bytes, AllocationKind kind) {
  const Allocation a = allocator_->allocate(bytes, kind);
  try {
    ledger_.allocated(a.id, a.bytes);
  } catch (...) {
    allocator_->release(a.id);
    throw;
  }
  markUiChanged();
  return a;
}

void Engine::Impl::releaseTracked(AllocationId id) noexcept {
  if (id == 0 || !ledger_.isLive(id)) return;
  try {
    ledger_.releasing(id);  // counted until the allocator reports it freed (SPEC 8.4)
  } catch (...) {
  }
  try {
    allocator_->release(id);
  } catch (...) {
  }
  markUiChanged();
}

void Engine::Impl::releaseCloud(DisplayCloud& cloud) noexcept {
  for (AllocationId id : {cloud.positions, cloud.intensity, cloud.rgba, cloud.label}) releaseTracked(id);
  ledger_.discharge(cloud.key);
}

CloudBuffers Engine::Impl::allocateBuffers(uint64_t capacity, bool intensity, bool rgba, bool label) {
  CloudBuffers b;
  if (capacity == 0) return b;
  try {
    Allocation a = allocateTracked(capacity * sizeof(PackedPosition), AllocationKind::Positions);
    b.positions = a.id;
    b.positionsPtr = static_cast<PackedPosition*>(a.cpuPtr);
    if (intensity) {
      a = allocateTracked(capacity * sizeof(IntensityValue), AllocationKind::Intensity);
      b.intensity = a.id;
      b.intensityPtr = static_cast<IntensityValue*>(a.cpuPtr);
    }
    if (rgba) {
      a = allocateTracked(capacity * sizeof(Rgba8), AllocationKind::Rgba);
      b.rgba = a.id;
      b.rgbaPtr = static_cast<Rgba8*>(a.cpuPtr);
    }
    if (label) {
      a = allocateTracked(capacity * sizeof(LabelValue), AllocationKind::Label);
      b.label = a.id;
      b.labelPtr = static_cast<LabelValue*>(a.cpuPtr);
    }
  } catch (...) {
    releaseBuffers(b);
    throw;
  }
  return b;
}

void Engine::Impl::releaseBuffers(CloudBuffers& buffers) noexcept {
  for (AllocationId id : {buffers.positions, buffers.intensity, buffers.rgba, buffers.label}) releaseTracked(id);
  buffers = CloudBuffers{};
}

FileError toFileError(const io::ReadError& error) noexcept {
  using io::ReadErrorCode;
  switch (error.code) {
    case ReadErrorCode::None: return FileError::None;
    case ReadErrorCode::NotFound: return FileError::NotFound;
    case ReadErrorCode::IoError: return FileError::IoError;
    case ReadErrorCode::InvalidHeader: return FileError::InvalidHeader;
    case ReadErrorCode::UnsupportedDataFormat: return FileError::UnsupportedDataFormat;
    case ReadErrorCode::UnsupportedFieldType: return FileError::UnsupportedFieldType;
    case ReadErrorCode::MissingCoordinates: return FileError::MissingCoordinates;
    case ReadErrorCode::PointCountMismatch: return FileError::PointCountMismatch;
    case ReadErrorCode::TooLarge: return FileError::TooLarge;
    case ReadErrorCode::Truncated: return FileError::Truncated;
    case ReadErrorCode::CorruptData: return FileError::CorruptData;
    case ReadErrorCode::Stale: return FileError::Changed;
    case ReadErrorCode::Cancelled: return FileError::None;
    case ReadErrorCode::OutOfMemory: return FileError::OutOfMemory;
    case ReadErrorCode::Internal: return FileError::Internal;
    case ReadErrorCode::NotLas: return FileError::NotLas;
    case ReadErrorCode::UnsupportedVersion: return FileError::UnsupportedVersion;
    case ReadErrorCode::UnsupportedPointFormat: return FileError::UnsupportedPointFormat;
    case ReadErrorCode::LazUnsupported: return FileError::LazUnsupported;
  }
  return FileError::Internal;
}

FileFormat fileFormatOf(const workspace::FileEntry& entry) noexcept {
  if (entry.header) {
    if (entry.header->format == io::CloudFormat::Pcd) return FileFormat::Pcd;
    return entry.header->compressed() ? FileFormat::Laz : FileFormat::Las;
  }
  const std::string_view name = entry.name;
  if (!io::hasCloudExtension(name)) return FileFormat::Unknown;
  if (!io::hasLasExtension(name)) return FileFormat::Pcd;
  const char last = name.back();
  return last == 'z' || last == 'Z' ? FileFormat::Laz : FileFormat::Las;
}

std::string failureDetail(const workspace::FileEntry& entry) {
  const io::ReadError* error = entry.loadFailed                               ? &entry.loadError
                               : entry.meta == workspace::MetaState::Failed ? &entry.metaError
                                                                            : nullptr;
  if (error == nullptr) return {};
  if (error->code == io::ReadErrorCode::UnsupportedVersion || error->code == io::ReadErrorCode::UnsupportedPointFormat) {
    return error->token;
  }
  return {};
}

bool markIfUnsupported(workspace::FileEntry& entry) {
  if (!entry.header || !entry.header->compressed()) return false;
  entry.loadFailed = true;
  entry.loadError = io::ReadError::make(io::ReadErrorCode::LazUnsupported);
  entry.loadFailedRevision = entry.header->revision();
  return true;
}

static_assert(static_cast<int>(io::UnitKind::Unspecified) == static_cast<int>(LengthUnit::Unspecified) &&
              static_cast<int>(io::UnitKind::Degree) == static_cast<int>(LengthUnit::Degree) &&
              static_cast<int>(io::UnitKind::Other) == static_cast<int>(LengthUnit::Other));

static_assert(static_cast<int>(io::HeaderWarningCode::ExtraBytesMismatch) ==
              static_cast<int>(HeaderWarningKind::ExtraBytesMismatch));
static_assert(static_cast<int>(io::CrsSource::Wkt) == static_cast<int>(CrsSourceKind::Wkt));

AxisUnitInfo toAxisUnitInfo(const io::AxisUnit& unit) {
  AxisUnitInfo info;
  info.kind = static_cast<LengthUnit>(unit.kind);
  info.name = unit.name;
  return info;
}

// ---- Errors and lifecycle -------------------------------------------------------------

void Engine::Impl::reportError(ErrorCode code) noexcept {
  lastError_ = code;
  ++errorSerial_;
  ++uiRevision_;
}

void Engine::Impl::afterCall() noexcept {
  if (!redrawRequested_) return;
  redrawRequested_ = false;
  notifier_.signal(EventKind::NeedsRedraw);
}

void Engine::Impl::shutdown() noexcept {
  if (shutDown_) return;
  shutDown_ = true;
  // 1. Cancel and wait for background work.
  cancelCompressedRead();
  if (syntheticCancel_) syntheticCancel_->store(true, std::memory_order_relaxed);
  if (scanCancel_) scanCancel_->store(true, std::memory_order_relaxed);
  for (auto& job : jobs_) {
    if (job->cancel) job->cancel->store(true, std::memory_order_relaxed);
  }
  decode_->shutdown();
  io_->shutdown();
  // 2. Stop receiving backend notifications, then return every allocation.
  //    The backend defers the actual free until the GPU is done with it.
  allocator_->setEventSink(nullptr);
  events_.drainAll();
  // Every live allocation goes back, whoever held it (jobs, cache, screen, carry).
  const std::vector<AllocationId> ids = ledger_.liveIds();
  jobs_.clear();
  try {
    cache_.takeAll();
  } catch (...) {
  }
  displayed_.reset();
  overlayClouds_.clear();
  carry_.reset();
  for (AllocationId id : ids) {
    try {
      allocator_->release(id);
    } catch (...) {
    }
  }
  ledger_.clear();
}

}  // namespace pointloom
