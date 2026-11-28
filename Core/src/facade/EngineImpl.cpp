#include "facade/EngineImpl.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <new>

namespace pointloom {
namespace {

constexpr size_t kMaxEventsPerCall = 64;
constexpr double kInteractionSettleSeconds = 0.150;
constexpr uint32_t kMaxSyntheticPoints = 50'000'000;
constexpr float kMinPointSizePt = 1.0f;
constexpr float kMaxPointSizePt = 8.0f;
constexpr double kRotateRadiansPerPoint = degToRad(0.3);
constexpr double kWheelZoomPerLine = 0.12;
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
  tasks_ = std::make_unique<TaskRunner>(config.workerThreads);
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
    case Action::PointSizeDown: {
      const float step = action == Action::PointSizeUp ? 1.0f : -1.0f;
      const float next = std::clamp(pointSizePt_ + step, kMinPointSizePt, kMaxPointSizePt);
      if (next != pointSizePt_) {
        pointSizePt_ = next;
        markUiChanged();
        requestRedraw();
      }
      break;
    }
    default:
      // Implemented in later milestones (see SPEC section 11).
      break;
  }
}

void Engine::Impl::debugLoadSyntheticCloud(uint32_t pointCount) {
  if (shutDown_) return;
  const uint64_t count = std::clamp<uint32_t>(pointCount, 1u, kMaxSyntheticPoints);

  // A new "workspace": stale results from the previous one must be dropped.
  if (activeJobCancel_) activeJobCancel_->store(true, std::memory_order_relaxed);
  ++workspaceEpoch_;
  ++viewRequestId_;
  if (publishing_) {
    releaseTracked(publishing_->positions);
    publishing_.reset();
  }

  const Allocation positions = allocateTracked(count * sizeof(PackedPosition), AllocationKind::Positions);
  auto cancel = std::make_shared<std::atomic<bool>>(false);
  activeJobCancel_ = cancel;
  loading_ = true;
  markUiChanged();
  requestRedraw();  // the displayed cloud (if any) is now drawn dimmed

  GenerationFinished header;
  header.workspaceEpoch = workspaceEpoch_;
  header.viewRequestId = viewRequestId_;
  header.positions = positions.id;
  header.pointCount = count;

  SyntheticCloudSpec spec;
  spec.pointCount = count;
  auto* out = static_cast<PackedPosition*>(positions.cpuPtr);

  const bool submitted = tasks_->submit([this, header, spec, out, cancel]() mutable {
    const auto t0 = std::chrono::steady_clock::now();
    header.stats = generateSyntheticCloud(spec, out, cancel.get());
    header.cancelled = !header.stats.has_value();
    header.elapsedMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // Worker threads never touch engine state; they only enqueue (ADR-013).
    events_.push(std::move(header));
    notifier_.signalPendingWork();
  });
  if (!submitted) {
    releaseTracked(positions.id);
    loading_ = false;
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

bool Engine::Impl::handleKey(const KeyEvent& /*event*/, Focus /*focus*/) {
  // Key mapping arrives in M2 (KeyboardRouter + pure mapping function).
  return false;
}

void Engine::Impl::handlePointer(const PointerEvent& e) {
  const double radiansPerPx = kRotateRadiansPerPoint / viewport_.backingScale;
  switch (e.kind) {
    case PointerKind::LeftDown:
      drag_ = hasModifier(e.modifiers, Modifier::Shift) ? DragMode::Pan : DragMode::Rotate;
      break;
    case PointerKind::RightDown:
      drag_ = DragMode::Pan;
      break;
    case PointerKind::LeftDrag:
    case PointerKind::RightDrag:
      if (drag_ == DragMode::Rotate) {
        camera::rotate(camera_, -e.dx * radiansPerPx, -e.dy * radiansPerPx);
        noteInteraction();
      } else if (drag_ == DragMode::Pan) {
        camera::pan(camera_, viewport_, e.dx, e.dy, panFallbackDepth());
        noteInteraction();
      }
      break;
    case PointerKind::LeftUp:
    case PointerKind::RightUp:
      drag_ = DragMode::None;
      break;
    case PointerKind::Scroll:
      if (e.precise) {
        // Trackpad: two-finger slide rotates, Shift + slide pans (SPEC 8.5).
        if (hasModifier(e.modifiers, Modifier::Shift)) {
          camera::pan(camera_, viewport_, e.dx, e.dy, panFallbackDepth());
        } else {
          camera::rotate(camera_, -e.dx * radiansPerPx, -e.dy * radiansPerPx);
        }
      } else {
        const double scale = std::exp(-static_cast<double>(e.dy) * kWheelZoomPerLine);
        camera::zoom(camera_, scale, camera::minZoomDistance(activeRadius()));
        markUiChanged();  // the zoom may move the pivot (push-forward)
      }
      noteInteraction();
      break;
    case PointerKind::Magnify: {
      const double scale = std::exp(-static_cast<double>(e.magnify));
      camera::zoom(camera_, scale, camera::minZoomDistance(activeRadius()));
      markUiChanged();
      noteInteraction();
      break;
    }
  }
}

void Engine::Impl::releaseAllInputs() noexcept { drag_ = DragMode::None; }

bool Engine::Impl::wantsContinuousRedraw() const noexcept {
  // No animations exist yet in M0 (inertia, held arrow keys and centring come later).
  return false;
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

void Engine::Impl::noteInteraction() noexcept {
  interacting_ = true;
  timers_.schedule(TimerKind::InteractionSettle, now() + kInteractionSettleSeconds);
  requestRedraw();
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
    case TimerKind::Count:
      break;
  }
}

void Engine::Impl::handleEvent(GenerationFinished& event) {
  const bool current = event.workspaceEpoch == workspaceEpoch_ && event.viewRequestId == viewRequestId_;
  if (!current || event.cancelled || !event.stats) {
    // Stale or cancelled: never shown, memory returned (SPEC 8.3 / 8.4).
    releaseTracked(event.positions);
    if (current) {
      loading_ = false;
      markUiChanged();
      requestRedraw();
    }
    return;
  }
  DisplayCloud cloud;
  cloud.positions = event.positions;
  cloud.pointCount = event.pointCount;
  cloud.stats = *event.stats;
  cloud.generateMs = event.elapsedMs;
  cloud.state = DisplayCloud::State::Publishing;
  publishing_ = cloud;
  allocator_->publish(event.positions);  // completion arrives as AllocationPublishedEvent
}

void Engine::Impl::handleEvent(const AllocationPublishedEvent& event) {
  if (!publishing_ || publishing_->positions != event.id) return;
  if (displayed_) releaseTracked(displayed_->positions);
  displayed_ = *publishing_;
  displayed_->state = DisplayCloud::State::Ready;
  publishing_.reset();
  loading_ = false;
  // The first cloud of a workspace is always shown with Reset View (SPEC 8.7).
  resetView();
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::handleEvent(const AllocationReleasedEvent& event) {
  if (releasingAllocations_.erase(event.id) > 0) markUiChanged();
}

// ---- Camera commands -------------------------------------------------------------

double Engine::Impl::activeRadius() const noexcept {
  if (!displayed_) return 0.0;
  return displayed_->stats.robustBounds.halfDiagonal();
}

double Engine::Impl::panFallbackDepth() const noexcept {
  // SPEC 8.7: use the depth of the visible cloud's robust centre when the pivot
  // is behind the camera. M0 has at most one visible cloud.
  if (displayed_ && !displayed_->stats.robustBounds.empty()) {
    const double depth = dot(displayed_->stats.robustBounds.center() - camera_.eyeWorld, camera::forward(camera_));
    if (depth > camera::kNearPlane) return depth;
  }
  return 10.0;
}

void Engine::Impl::fitActive(bool fullExtent) {
  if (!displayed_) return;
  const Bounds3d& bounds = fullExtent ? displayed_->stats.sourceBounds : displayed_->stats.robustBounds;
  if (!camera::fitBounds(camera_, viewport_, bounds, PivotSource::ActiveCenter)) {
    raiseToast(ToastKind::NoPoints);
    return;
  }
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::resetView() {
  if (!displayed_) return;
  camera::resetOrientation(camera_, displayed_->stats.principalYaw, displayed_->stats.robustBounds);
  fitActive(false);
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

// ---- Snapshots ------------------------------------------------------------------------

UiSnapshot Engine::Impl::snapshot() const {
  UiSnapshot s;
  s.revision = uiRevision_;
  s.colorMode = colorMode_;
  s.pointSizePt = pointSizePt_;
  s.lastError = lastError_;
  s.errorSerial = errorSerial_;
  s.hasData = displayed_.has_value();
  s.hud.status = loading_ ? LoadStatus::Loading : LoadStatus::Idle;
  s.hud.toast = toast_;
  s.hud.pivotWorld = camera_.pivotWorld;
  s.hud.pivotSource = camera_.pivotSource;
  if (displayed_) {
    const CloudStats& st = displayed_->stats;
    s.hud.sourcePointCount = st.sourcePointCount;
    s.hud.loadedPointCount = displayed_->pointCount;
    s.hud.extent = st.robustBounds.size();
    s.legend.mode = ColorMode::Height;
    s.legend.available = !st.robustBounds.empty();
    s.legend.low = st.robustBounds.min.z;
    s.legend.high = st.robustBounds.max.z;
    s.inspector.origin = st.origin;
    s.inspector.sourceBoundsMin = st.sourceBounds.min;
    s.inspector.sourceBoundsMax = st.sourceBounds.max;
    s.inspector.robustBoundsMin = st.robustBounds.min;
    s.inspector.robustBoundsMax = st.robustBounds.max;
    s.inspector.maxLocalMagnitude = st.maxLocalMagnitude;
    s.inspector.generateMs = displayed_->generateMs;
  }
  uint64_t inUse = 0;
  for (const auto& [id, bytes] : liveAllocations_) inUse += bytes;
  for (const auto& [id, bytes] : releasingAllocations_) inUse += bytes;
  s.perf.memoryInUseBytes = inUse;
  s.perf.memoryBudgetBytes = memoryBudgetBytes_;
  s.perf.lastFramePoints = lastFramePoints_;
  return s;
}

RenderSceneSnapshot Engine::Impl::buildRenderSnapshot() {
  RenderSceneSnapshot snap;
  snap.frameId = ++frameId_;
  snap.viewportWidthPx = static_cast<uint32_t>(viewport_.widthPx);
  snap.viewportHeightPx = static_cast<uint32_t>(viewport_.heightPx);
  snap.backingScale = static_cast<float>(viewport_.backingScale);
  snap.colorMode = colorMode_;
  snap.pointSizePx = static_cast<float>(pointSizePt_ * viewport_.backingScale);
  snap.interacting = interacting_;
  snap.viewRotation = toColumnMajor(camera::viewRotation(camera_));
  snap.projection = toColumnMajor(camera::projection(camera_, viewport_));
  lastFramePoints_ = 0;
  if (!viewport_.valid() || !displayed_ || displayed_->state != DisplayCloud::State::Ready) return snap;

  const CloudStats& st = displayed_->stats;
  DrawCloud cloud;
  cloud.positions = displayed_->positions;
  cloud.pointCount = displayed_->pointCount;
  // Camera-relative transform (SPEC 8.6): subtract in double, then convert.
  const Vec3d offset = st.origin - camera_.eyeWorld;
  cloud.originRel[0] = static_cast<float>(offset.x);
  cloud.originRel[1] = static_cast<float>(offset.y);
  cloud.originRel[2] = static_cast<float>(offset.z);
  if (!st.robustBounds.empty()) {
    cloud.heightLowLocal = static_cast<float>(st.robustBounds.min.z - st.origin.z);
    cloud.heightHighLocal = static_cast<float>(st.robustBounds.max.z - st.origin.z);
  }
  if (cloud.heightHighLocal <= cloud.heightLowLocal) cloud.heightHighLocal = cloud.heightLowLocal + 1.0f;
  cloud.dimmed = loading_;  // ADR-010: the old cloud stays visible, dimmed
  cloud.pickIdBase = 1;
  snap.clouds.push_back(cloud);
  lastFramePoints_ = cloud.pointCount;
  return snap;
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
  if (activeJobCancel_) activeJobCancel_->store(true, std::memory_order_relaxed);
  tasks_->shutdown();
  // 2. Stop receiving backend notifications, then return every allocation.
  //    The backend defers the actual free until the GPU is done with it.
  allocator_->setEventSink(nullptr);
  events_.drainAll();
  publishing_.reset();
  displayed_.reset();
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
