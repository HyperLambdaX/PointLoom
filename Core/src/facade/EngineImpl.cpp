#include "facade/EngineImpl.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <new>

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
  memoryBudgetBytes_ = defaultMemoryBudget(config.physicalMemoryBytes);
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
      return !workspace_.navigation().empty();
    case Action::BrowseEnclosingFolder:
      return workspace_.kind() == WorkspaceKind::SingleFile;
    case Action::ReloadFolder:
      return workspace_.kind() != WorkspaceKind::None;
    case Action::FitActive:
    case Action::FitActiveFullExtent:
    case Action::ResetView:
    case Action::ToggleHud:
    case Action::PointSizeUp:
    case Action::PointSizeDown:
    case Action::ColorHeight:
    case Action::ColorIntensity:
    case Action::ColorRgb:
    case Action::ColorLabel:
    case Action::ColorByCloud:
      return true;
    case Action::PickPivot:
      return pickingPivot_ || hasDrawnPoints();
    case Action::PivotAtScreenCenter:
      return hasDrawnPoints();
    case Action::CancelLoad:
      return requested_ != 0 || job_.has_value() || debounceFile_ != 0;
    default:
      return false;  // later milestones: the key passes through
  }
}

void Engine::Impl::debugLoadSyntheticCloud(uint32_t pointCount) {
  if (shutDown_) return;
  const uint64_t count = std::clamp<uint32_t>(pointCount, 1u, kMaxSyntheticPoints);

  // A new (empty) workspace: stale results from the previous one are dropped.
  beginWorkspace(WorkspaceKind::None, {}, /*keepDisplayed=*/true);
  // Positions and every attribute, so all colour modes can be tried.
  GenerationFinished header;
  SyntheticTarget target;
  try {
    const Allocation positions = allocateTracked(count * sizeof(PackedPosition), AllocationKind::Positions);
    header.positions = positions.id;
    target.positions = static_cast<PackedPosition*>(positions.cpuPtr);
    const Allocation intensity = allocateTracked(count * sizeof(IntensityValue), AllocationKind::Intensity);
    header.intensity = intensity.id;
    target.intensity = static_cast<IntensityValue*>(intensity.cpuPtr);
    const Allocation rgba = allocateTracked(count * sizeof(Rgba8), AllocationKind::Rgba);
    header.rgba = rgba.id;
    target.rgba = static_cast<Rgba8*>(rgba.cpuPtr);
    const Allocation label = allocateTracked(count * sizeof(LabelValue), AllocationKind::Label);
    header.label = label.id;
    target.label = static_cast<LabelValue*>(label.cpuPtr);
  } catch (...) {
    for (AllocationId id : {header.positions, header.intensity, header.rgba, header.label}) releaseTracked(id);
    throw;
  }
  auto cancel = std::make_shared<std::atomic<bool>>(false);
  syntheticCancel_ = cancel;
  syntheticLoading_ = true;
  markUiChanged();
  requestRedraw();

  header.workspaceEpoch = workspaceEpoch_;
  header.viewRequestId = viewRequestId_;
  header.positionData = target.positions;
  header.pointCount = count;

  SyntheticCloudSpec spec;
  spec.pointCount = count;

  const bool submitted = decode_->submit([this, header, spec, target, cancel]() mutable {
    const auto t0 = std::chrono::steady_clock::now();
    header.stats = generateSyntheticCloud(spec, target, cancel.get());
    header.cancelled = !header.stats.has_value();
    header.elapsedMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // Worker threads never touch engine state; they only enqueue (ADR-013).
    events_.push(std::move(header));
    notifier_.signalPendingWork();
  });
  if (!submitted) {
    for (AllocationId id : {header.positions, header.intensity, header.rgba, header.label}) releaseTracked(id);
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
  requestRedraw();
}

double Engine::Impl::nextDeadline() const noexcept {
  const double earliest = timers_.earliest();
  if (!std::isfinite(earliest)) return -1.0;
  return std::max(0.0, earliest - now());
}

void Engine::Impl::onMemoryPressure(int32_t level) noexcept { memoryPressure_ = level; }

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
    case TimerKind::PivotMarkerFade:
      if (now() >= markerHoldUntil_ + kPivotMarkerFadeSeconds - 1e-9) {
        markerFading_ = false;  // gone: one more frame without it
      } else {
        markerFading_ = true;  // fading: draw every frame until it is gone
        timers_.schedule(TimerKind::PivotMarkerFade, markerHoldUntil_ + kPivotMarkerFadeSeconds);
      }
      requestRedraw();
      break;
    case TimerKind::Count:
      break;
  }
}

void Engine::Impl::handleEvent(GenerationFinished& event) {
  const bool current = event.workspaceEpoch == workspaceEpoch_ && event.viewRequestId == viewRequestId_;
  if (!current || event.cancelled || !event.stats) {
    // Stale or cancelled: never shown, memory returned (SPEC 8.3 / 8.4).
    for (AllocationId id : {event.positions, event.intensity, event.rgba, event.label}) releaseTracked(id);
    if (current) {
      syntheticLoading_ = false;
      markUiChanged();
      requestRedraw();
    }
    return;
  }
  DisplayCloud cloud;
  cloud.file = 0;
  cloud.epoch = event.workspaceEpoch;
  cloud.positions = event.positions;
  cloud.intensity = event.intensity;
  cloud.rgba = event.rgba;
  cloud.label = event.label;
  cloud.positionData = event.positionData;
  cloud.pointCount = event.pointCount;
  cloud.stats = *event.stats;
  cloud.generateMs = event.elapsedMs;
  cloud.state = DisplayCloud::State::Publishing;
  publishing_ = std::move(cloud);
  publishingCamera_ = SwitchCamera::Policy;
  const std::vector<AllocationId> ids = publishing_->allocations();
  unpublished_ = std::unordered_set<AllocationId>(ids.begin(), ids.end());
  for (AllocationId id : ids) allocator_->publish(id);  // completions arrive as AllocationPublishedEvent
}

void Engine::Impl::handleEvent(const AllocationPublishedEvent& event) {
  if (!publishing_ || unpublished_.erase(event.id) == 0) return;
  if (unpublished_.empty()) finishPublish();
}

void Engine::Impl::handleEvent(const AllocationReleasedEvent& event) {
  if (releasingAllocations_.erase(event.id) > 0) markUiChanged();
}

void Engine::Impl::raiseToast(ToastKind kind) noexcept {
  toast_.kind = kind;
  toast_.serial = ++toastSerial_;
  markUiChanged();
}

// ---- Memory ---------------------------------------------------------------------------

Allocation Engine::Impl::allocateTracked(size_t bytes, AllocationKind kind) {
  liveAllocations_.reserve(liveAllocations_.size() + 1);
  const Allocation a = allocator_->allocate(bytes, kind);
  liveAllocations_.emplace(a.id, a.bytes);
  markUiChanged();
  return a;
}

void Engine::Impl::releaseTracked(AllocationId id) noexcept {
  auto it = liveAllocations_.find(id);
  if (it == liveAllocations_.end()) return;
  const size_t bytes = it->second;
  liveAllocations_.erase(it);
  try {
    releasingAllocations_.emplace(id, bytes);
  } catch (...) {
  }
  try {
    allocator_->release(id);
  } catch (...) {
  }
  markUiChanged();
}

void Engine::Impl::releaseCloud(DisplayCloud& cloud) noexcept {
  for (AllocationId id : cloud.allocations()) releaseTracked(id);
}

std::vector<AllocationId> DisplayCloud::allocations() const {
  std::vector<AllocationId> ids;
  for (AllocationId id : {positions, intensity, rgba, label}) {
    if (id != 0) ids.push_back(id);
  }
  return ids;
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
  }
  return FileError::Internal;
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
  if (syntheticCancel_) syntheticCancel_->store(true, std::memory_order_relaxed);
  if (scanCancel_) scanCancel_->store(true, std::memory_order_relaxed);
  if (job_ && job_->cancel) job_->cancel->store(true, std::memory_order_relaxed);
  decode_->shutdown();
  io_->shutdown();
  // 2. Stop receiving backend notifications, then return every allocation.
  //    The backend defers the actual free until the GPU is done with it.
  allocator_->setEventSink(nullptr);
  events_.drainAll();
  job_.reset();
  publishing_.reset();
  displayed_.reset();
  carry_.reset();
  for (const auto& [id, bytes] : liveAllocations_) {
    try {
      allocator_->release(id);
    } catch (...) {
    }
  }
  liveAllocations_.clear();
  releasingAllocations_.clear();
}

}  // namespace pointloom
